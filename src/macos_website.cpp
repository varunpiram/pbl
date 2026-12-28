#include "macos_website.hpp"
#include "dns.hpp"
#include "services.hpp"
#include "hosts.hpp"
#include "storage.hpp"
#include "process.hpp"
#include <sstream>
#include <sys/stat.h>

namespace blocker {
MacOSWebsite::MacOSWebsite(ResourceDefinition definition, fs::path state)
    : definition_(std::move(definition)), state_(std::move(state)) {
}

static constexpr auto pfAnchor = R"(anchor "productivity-blocker/*")";

std::string repairedPFConfig(const std::string& config) {
    std::istringstream input(config);
    std::string line, rules;
    while (std::getline(input, line)) {
        line = line.substr(0, line.find('#'));
        line.erase(0, line.find_first_not_of(" \t"));
        line.erase(line.find_last_not_of(" \t\r") + 1);
        if (line == pfAnchor)
            return config;
        if (!line.empty())
            rules += line + "\n";
    }
    // Only repair the stock macOS ruleset after an OS update.
    require(rules == R"(scrub-anchor "com.apple/*"
nat-anchor "com.apple/*"
rdr-anchor "com.apple/*"
dummynet-anchor "com.apple/*"
anchor "com.apple/*"
load anchor "com.apple" from "/etc/pf.anchors/com.apple"
)",
            "Custom PF configuration: add the productivity-blocker anchor manually");
    return config + "\n" + pfAnchor + "\n";
}

static void ensurePFEnabled() {
    const auto hasAnchor = [](const std::string& rules) {
        return ("\n" + rules).find(std::string("\n") + pfAnchor + " all\n") != std::string::npos;
    };
    auto rules = run({"/sbin/pfctl", "-s", "rules"});
    require(rules.status == 0, "Cannot inspect PF rules: " + rules.output);
    if (!hasAnchor(rules.output)) {
        std::istringstream input(rules.output);
        std::string line;
        while (std::getline(input, line))
            require(line.empty() || line == "anchor \"com.apple/*\" all" ||
                        line == "scrub-anchor \"com.apple/*\" all fragment reassemble" ||
                        line.starts_with("No ALTQ") || line.starts_with("ALTQ related"),
                    "PF has custom active rules; install the productivity-blocker anchor without "
                    "replacing them");
        const fs::path path = "/etc/pf.conf";
        struct stat st{};
        require(lstat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == 0 &&
                    st.st_gid == 0 && !(st.st_mode & 0022),
                "Unexpected PF configuration ownership or permissions");
        auto before = readText(path);
        auto after = repairedPFConfig(before);
        if (before != after) {
            fs::copy_file(path, "/etc/pf.conf.pbl-backup", fs::copy_options::skip_existing);
            require(readText(path) == before, "PF configuration changed during repair");
            atomicWrite(path, after, st.st_mode & 0777);
        }
        checked({"/sbin/pfctl", "-R", "-f", path.string()});
        rules = run({"/sbin/pfctl", "-s", "rules"});
        require(rules.status == 0 && hasAnchor(rules.output),
                "PF did not load the productivity-blocker anchor");
    }
    auto status = run({"/sbin/pfctl", "-s", "info"});
    require(status.status == 0, "Cannot inspect PF status: " + status.output);
    if (status.output.find("Status: Enabled") == std::string::npos)
        checked({"/sbin/pfctl", "-E"});
}

static AddressCache loadAddresses(const fs::path& file, const fs::path& legacy, Timestamp now) {
    AddressCache previous;
    if (fs::exists(file)) {
        std::istringstream input(readText(file));
        std::string address;
        Timestamp expiry;
        while (input >> address >> expiry) {
            require(isIPAddress(address), "Invalid cached IP");
            previous[address] = expiry;
        }
        require(input.eof(), "Invalid DNS cache");
    }
    if (!fs::exists(file) && fs::exists(legacy)) {
        std::istringstream input(readText(legacy));
        std::string line;
        while (std::getline(input, line)) {
            auto address = line.substr(line.find_last_of(' ') + 1);
            if (line.starts_with("block ") && isIPAddress(address))
                previous[address] = now + 60;
        }
    }
    return previous;
}

void MacOSWebsite::block() {
    auto coverage = services().coverage(definition_.target);
    updateHosts(definition_.id, coverage.hosts);
    ensurePFEnabled();
    const auto file = state_ / (definition_.id + ".dns");
    const auto rulesFile = state_ / (definition_.id + ".pf");
    auto now = currentTime();
    auto previous = loadAddresses(file, rulesFile, now);
    auto addresses = refreshAddresses(
        previous,
        [&] {
            return resolveAddresses(definition_.target, now, coverage.endpoints);
        },
        now);
    install(previous, addresses);
}

void MacOSWebsite::includeRecent(const AddressCache& recent) {
    if (!definition_.monitorsDNS() || recent.empty())
        return;
    auto now = currentTime();
    auto previous =
        loadAddresses(state_ / (definition_.id + ".dns"), state_ / (definition_.id + ".pf"), now);
    auto addresses = previous;
    for (const auto& [address, expiry] : recent)
        if (expiry > now && isIPAddress(address))
            addresses[address] = std::max(addresses[address], expiry);
    if (addresses == previous)
        return;
    ensurePFEnabled();
    install(previous, addresses);
}

void MacOSWebsite::install(const AddressCache& previous, const AddressCache& addresses) {
    const auto file = state_ / (definition_.id + ".dns");
    const auto rulesFile = state_ / (definition_.id + ".pf");
    const auto anchor = "productivity-blocker/" + definition_.id;
    const std::string filter = "table <blocked> persist\n"
                               "block return out quick to <blocked>\n"
                               "block drop in quick from <blocked>\n";
    auto active = run({"/sbin/pfctl", "-a", anchor, "-s", "rules"});
    bool reinstall = !fs::exists(rulesFile) || readText(rulesFile) != filter ||
                     active.status != 0 ||
                     active.output.find("out quick from any to <blocked>") == std::string::npos ||
                     active.output.find("in quick from <blocked>") == std::string::npos;
    if (reinstall) {
        atomicWrite(rulesFile, filter);
        checked({"/sbin/pfctl", "-a", anchor, "-f", rulesFile.string()});
    }
    std::vector<std::string> replace{"/sbin/pfctl", "-a", anchor, "-t", "blocked", "-T", "replace"};
    std::ostringstream cache;
    for (const auto& [address, expiry] : addresses) {
        replace.push_back(address);
        cache << address << ' ' << expiry << '\n';
    }
    checked(replace);
    for (const auto& [address, expiry] : addresses)
        if (reinstall || !previous.contains(address)) {
            // Existing PF state bypasses new filter rules, in either direction.
            checked({"/sbin/pfctl", "-k",
                     address.find(':') == std::string::npos ? "0.0.0.0/0" : "::/0", "-k", address});
            checked({"/sbin/pfctl", "-k", address});
        }
    atomicWrite(file, cache.str());
}

void MacOSWebsite::unblock() {
    const auto file = state_ / (definition_.id + ".pf");
    if (fs::exists(file)) {
        const auto anchor = "productivity-blocker/" + definition_.id;
        checked({"/sbin/pfctl", "-a", anchor, "-f", "/dev/null"});
        checked({"/sbin/pfctl", "-a", anchor, "-t", "blocked", "-T", "kill"});
        fs::remove(file);
    }
    updateHosts(definition_.id, {});
    fs::remove(state_ / (definition_.id + ".dns"));
    fs::remove(state_ / (definition_.id + ".addresses"));
}
}
