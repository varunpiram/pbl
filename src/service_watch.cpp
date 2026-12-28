#include "config.h"
#include "macos_website.hpp"
#include "observations.hpp"
#include "storage.hpp"
#include <SystemConfiguration/SystemConfiguration.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <iostream>
#include <memory>
#include <pcap/pcap.h>
#include <thread>

namespace blocker {
namespace {
using Capture = std::unique_ptr<pcap_t, decltype(&pcap_close)>;
using Interfaces = std::map<std::string, std::string>;

// Restrict the kernel filter to DNS traffic to/from local addresses on default routes.
Interfaces interfaces() {
    std::set<std::string> primary;
    for (auto key : {CFSTR("State:/Network/Global/IPv4"), CFSTR("State:/Network/Global/IPv6")}) {
        auto value = SCDynamicStoreCopyValue(nullptr, key);
        if (!value)
            continue;
        if (CFGetTypeID(value) == CFDictionaryGetTypeID()) {
            auto name = static_cast<CFStringRef>(CFDictionaryGetValue(
                static_cast<CFDictionaryRef>(value), CFSTR("PrimaryInterface")));
            char buffer[64];
            if (name && CFGetTypeID(name) == CFStringGetTypeID() &&
                CFStringGetCString(name, buffer, sizeof(buffer), kCFStringEncodingASCII))
                primary.insert(buffer);
        }
        CFRelease(value);
    }
    Interfaces result;
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0)
        return {};
    for (auto* p = list; p; p = p->ifa_next) {
        auto* addr = p->ifa_addr;
        if (!addr || !primary.contains(p->ifa_name))
            continue;
        int family = addr->sa_family;
        if (family != AF_INET && family != AF_INET6)
            continue;
        char ip[INET6_ADDRSTRLEN];
        const void* bytes =
            family == AF_INET
                ? static_cast<void*>(&reinterpret_cast<sockaddr_in*>(addr)->sin_addr)
                : static_cast<void*>(&reinterpret_cast<sockaddr_in6*>(addr)->sin6_addr);
        if (!inet_ntop(family, bytes, ip, sizeof(ip)))
            continue;
        auto& filter = result[p->ifa_name];
        if (!filter.empty())
            filter += " or ";
        filter += dnsFilter(ip);
    }
    freeifaddrs(list);
    return result;
}

struct Listener {
    Capture capture{nullptr, pcap_close};
    size_t header = 0;

    Listener(const std::string& name, const std::string& filter) {
        char error[PCAP_ERRBUF_SIZE]{};
        capture.reset(pcap_open_live(name.c_str(), 4608, 0, 100, error));
        auto* p = capture.get();
        require(p, "DNS observation unavailable");
        switch (pcap_datalink(p)) {
        case DLT_EN10MB:
            header = 14;
            break;
        case DLT_NULL:
        case DLT_LOOP:
            header = 4;
            break;
        case DLT_RAW:
            break;
        default:
            throw std::runtime_error("Unsupported DNS interface");
        }
        bpf_program program{};
        require(pcap_compile(p, &program, filter.c_str(), 1, PCAP_NETMASK_UNKNOWN) == 0,
                "Cannot prepare DNS filter");
        int installed = pcap_setfilter(p, &program);
        pcap_freecode(&program);
        require(installed == 0 && pcap_setnonblock(p, 1, error) == 0, "Cannot start DNS observer");
        fcntl(pcap_fileno(p), F_SETFD, FD_CLOEXEC);
    }

    void read(Observations& data, Timestamp now) {
        for (int i = 0; i < 256; ++i) {
            pcap_pkthdr* info;
            const u_char* packet;
            int result = pcap_next_ex(capture.get(), &info, &packet);
            if (!result)
                break;
            require(result == 1, "DNS interface went away");
            if (info->caplen == info->len && info->caplen > header)
                data.receive({packet + header, info->caplen - header}, now);
        }
    }
};
}

void observeServices() {
    const fs::path state = PBL_STATE;
    Observations data;
    Interfaces devices;
    std::vector<Listener> listeners;
    Timestamp refresh = 0, retry = 0;
    fs::file_time_type version{};
    Schedule plan;
    std::map<std::string, AddressCache> applied;
    for (;;) {
        auto now = currentTime();
        auto changed = fs::last_write_time(state / "schedule.txt");
        if (changed != version) {
            plan = loadSchedule(state);
            data.targets.clear();
            for (const auto& [id, set] : plan.sets)
                for (const auto& rid : set.resources) {
                    const auto& resource = plan.resources.at(rid);
                    if (resource.monitorsDNS())
                        data.targets[rid] = services().domains(resource.target);
                }
            if (data.targets.empty())
                return;
            version = changed;
            applied.clear();
        }
        if (now >= refresh || refresh - now > 10) {
            auto current = interfaces();
            if (devices != current || listeners.size() != current.size()) {
                listeners.clear();
                devices = current;
                for (const auto& [name, filter] : current)
                    try {
                        listeners.emplace_back(name, filter);
                    } catch (const std::exception& e) {
                        std::cerr << e.what() << '\n';
                    }
            }
            refresh = now + 10;
        }
        data.expire(now);
        for (auto& listener : listeners)
            listener.read(data, now);
        std::erase_if(applied, [&](const auto& entry) {
            return !data.recent.contains(entry.first);
        });
        auto active = currentOperations(plan, now);
        for (const auto& [id, cache] : data.recent) {
            if (!active.contains(id) || !active.at(id).block) {
                applied.erase(id);
                continue;
            }
            if (now < retry || applied[id] == cache)
                continue;
            // Serialize with the normal worker and recheck the deadline under lock.
            FileLock lock(state / "schedule.lock");
            if (version != fs::last_write_time(state / "schedule.txt"))
                break;
            auto current = currentOperations(plan, currentTime());
            if (!current.contains(id) || !current.at(id).block)
                continue;
            try {
                MacOSWebsite(plan.resources.at(id), state).includeRecent(cache);
                applied[id] = cache;
            } catch (const std::exception& error) {
                // Keep pre-block observations across temporary firewall failures.
                std::cerr << error.what() << '\n';
                retry = now + 30;
            }
        }
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }
}
}
