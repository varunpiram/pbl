#include "config.h"
#include "executor.hpp"
#include "storage.hpp"
#include "macos_environment.hpp"
#include "macos_app.hpp"
#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <fcntl.h>
#include <iostream>
#include <sys/event.h>
#include <sys/stat.h>
#include <tuple>
#include <unistd.h>

namespace blocker {
Executor::Executor(fs::path state, MacOSEnvironment& environment)
    : state_(fs::absolute(state)), environment_(environment) {
    require(geteuid() == 0 && state_ == fs::path(PBL_STATE),
            "Executor requires root and the system state directory");
    umask(0077);
    fs::create_directories(state_);
    struct stat st{};
    require(lstat(state_.c_str(), &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == geteuid() &&
                !(st.st_mode & 0022),
            "State directory must be owned by this user and not group/world writable");
}

Schedule Executor::load() {
    // Resolve the system link on each load so a long-lived process cannot
    // keep using a cached old zone. TZ is local to this process.
    auto zoneFile = fs::canonical("/etc/localtime");
    require(setenv("TZ", zoneFile.c_str(), 1) == 0, "Cannot select system timezone");
    tzset();
    auto schedule = loadSchedule(state_);
    // A sleeping worker can miss the zone change and then wake inside a window
    // that only started in the old zone. Carry forward only pre-travel locks.
    struct stat zone{}, saved{};
    if (lstat("/etc/localtime", &zone) == 0 &&
        stat((state_ / "schedule.txt").c_str(), &saved) == 0 &&
        std::tie(zone.st_mtime, zone.st_mtimespec.tv_nsec) >
            std::tie(saved.st_mtime, saved.st_mtimespec.tv_nsec))
        schedule.operations = resolveSchedule(schedule, currentTime(), zone.st_mtime);
    return schedule;
}

void Executor::applyCurrent(const Schedule& schedule, Timestamp since) {
    auto current = currentOperations(schedule, currentTime());
    std::string errors;
    for (const auto& [id, definition] : schedule.resources) {
        if (since >= 0 && (!current.contains(id) || current.at(id).time <= since))
            continue;
        try {
            auto resource = environment_.resource(definition);
            if (current.contains(id) && current.at(id).block)
                Block{}.execute(*resource);
            else
                Unblock{}.execute(*resource);
        } catch (const std::exception& e) {
            errors += id + ": " + e.what() + "\n";
        }
    }
    require(errors.empty(), "Some resource operations failed:\n" + errors);
}

void Executor::commit(Schedule& schedule) {
    schedule.operations = resolveSchedule(schedule);
    saveSchedule(state_, schedule);
    environment_.synchronizeJobs(schedule, currentTime());
    applyCurrent(schedule);
}

static std::string registerResource(Schedule& schedule, ResourceDefinition definition) {
    validateId(definition.id);
    definition = validateResource(std::move(definition));
    for (auto& [id, r] : schedule.resources)
        if (r.type == definition.type && r.target == definition.target &&
            r.user == definition.user && r.monitorsDNS() == definition.monitorsDNS()) {
            if (r.type == "app") {
                appRequirement(r.target, r.requirement);
                if (r.requirement.empty())
                    r.requirement = definition.requirement;
            }
            return id;
        }
    require(!schedule.resources.contains(definition.id), "Resource ID already exists");
    auto id = definition.id;
    schedule.resources.emplace(id, std::move(definition));
    return id;
}

void Executor::saveSet(BlockSet set, std::vector<ResourceDefinition> resources,
                       std::vector<WeeklyWindow> windows) {
    FileLock lock(state_ / "schedule.lock");
    auto schedule = load();
    validateId(set.id);
    set.resources.clear();
    for (auto& resource : resources)
        set.resources.push_back(registerResource(schedule, std::move(resource)));
    std::sort(set.resources.begin(), set.resources.end());
    set.resources.erase(std::unique(set.resources.begin(), set.resources.end()),
                        set.resources.end());
    for (auto& w : windows) {
        w.set = set.id;
        require(w.day >= 0 && w.day < 7 && w.start >= 0 && w.start < 1440 && w.end >= 0 &&
                    w.end < 1440,
                "Invalid weekly window");
    }
    requireValidSetEdit(schedule, set, windows, currentTime());
    std::erase_if(schedule.weekly, [&](const WeeklyWindow& w) {
        return w.set == set.id;
    });
    schedule.weekly.insert(schedule.weekly.end(), windows.begin(), windows.end());
    schedule.sets[set.id] = std::move(set);
    commit(schedule);
}

void Executor::removeSet(const std::string& set) {
    FileLock lock(state_ / "schedule.lock");
    auto schedule = load();
    requireEditable(schedule, set, currentTime());
    require(schedule.sets.erase(set) != 0, "Unknown set");
    std::erase_if(schedule.requests, [&](const Request& r) {
        return r.set == set;
    });
    std::erase_if(schedule.weekly, [&](const WeeklyWindow& w) {
        return w.set == set;
    });
    std::erase_if(schedule.operations, [&](const Operation& op) {
        return op.set && op.target == set;
    });
    commit(schedule);
}

void Executor::submit(const std::vector<Submission>& submissions) {
    FileLock lock(state_ / "schedule.lock");
    auto schedule = load();
    schedule = applySubmissions(std::move(schedule), submissions, currentTime());
    commit(schedule);
}

// launchd calendar jobs can continue firing in the previous time zone.
// Watch the directories because both files are replaced by rename.
void Executor::monitor() {
    int queue = kqueue();
    require(queue >= 0, "Cannot create scheduler queue");
    struct kevent event{};
    for (const auto& directory : {state_, fs::path("/etc")}) {
        int fd = open(directory.c_str(), O_EVTONLY | O_CLOEXEC);
        require(fd >= 0, "Cannot watch " + directory.string());
        EV_SET(&event, fd, EVFILT_VNODE, EV_ADD | EV_CLEAR, NOTE_WRITE, 0, nullptr);
        require(kevent(queue, &event, 1, nullptr, 0, nullptr) == 0,
                "Cannot watch schedule changes");
    }
    Timestamp last = 0, renew = 0;
    fs::path zone;
    for (;;) {
        Timestamp wake;
        {
            FileLock lock(state_ / "schedule.lock");
            auto currentZone = fs::canonical("/etc/localtime");
            auto schedule = load();
            auto now = currentTime();
            try {
                if (now < last || now >= renew || zone != currentZone) {
                    commit(schedule);
                    renew = now + 86400;
                } else if (std::ranges::any_of(schedule.operations, [&](const Operation& op) {
                               return !op.set && last < op.time && op.time <= now;
                           })) {
                    // An unrelated deadline must not rewrite an already protected app's ACL.
                    environment_.synchronizeWebsiteJobs(schedule, now);
                    applyCurrent(schedule, last);
                }
            } catch (const std::exception& error) {
                std::cerr << error.what() << '\n';
                renew = now + 60;
            }
            last = now;
            zone = currentZone;
            // Periodic fallback for clock jumps or missed filesystem notifications.
            wake = std::min(renew, now + 60);
            for (const auto& op : schedule.operations)
                if (!op.set && op.time > now)
                    wake = std::min(wake, op.time);
        }
        EV_SET(&event, 1, EVFILT_TIMER, EV_ADD | EV_ONESHOT,
               NOTE_SECONDS | NOTE_ABSOLUTE | NOTE_MACH_CONTINUOUS_TIME, wake, nullptr);
        struct kevent ready{};
        int count = kevent(queue, &event, 1, &ready, 1, nullptr);
        if (count < 0 && errno == EINTR)
            continue;
        require(count == 1 && !(ready.flags & EV_ERROR), "Cannot wait for schedule changes");
    }
}

void Executor::recover() {
    FileLock lock(state_ / "schedule.lock");
    auto schedule = load();
    commit(schedule);
}

void Executor::refreshWebsites() {
    FileLock lock(state_ / "schedule.lock");
    auto schedule = load();
    std::erase_if(schedule.resources, [](const auto& entry) {
        return entry.second.type != "website";
    });
    applyCurrent(schedule);
}

Schedule Executor::inspect() {
    FileLock lock(state_ / "schedule.lock");
    return load();
}
}
