#include "hosts.hpp"
#include "macos_website.hpp"
#include "process.hpp"
#include "storage.hpp"
#include <cstdlib>
#include <iostream>
#include <unistd.h>

namespace blocker {
using Args = std::vector<std::string>;
static const std::string outbound = "block return out quick from any to <blocked>\n";
static const std::string inbound = "block drop in quick from <blocked> to any\n";
static std::string live;
static std::vector<Args> changes;
static bool hostsBlocked;

void updateHosts(const std::string&, const Args& names) {
    hostsBlocked = !names.empty();
}

CommandResult run(const Args& args) {
    if (args == Args{"/sbin/pfctl", "-s", "rules"})
        return {0, "anchor \"productivity-blocker/*\" all\n"};
    if (args == Args{"/sbin/pfctl", "-s", "info"})
        return {0, "Status: Enabled\n"};
    require(args == Args{"/sbin/pfctl", "-a", "productivity-blocker/test", "-s", "rules"},
            "Unexpected PF query");
    return {0, live};
}

void checked(const Args& cmd) {
    changes.push_back(cmd);
    if (cmd.at(1) == "-k")
        return;
    require(cmd.at(1) == "-a" && cmd.at(2) == "productivity-blocker/test", "Wrong anchor");
    if (cmd.at(3) == "-f") {
        if (cmd.at(4) == "/dev/null") {
            live.clear();
            return;
        }
        require(readText(cmd[4]) == "table <blocked> persist\nblock return out quick to <blocked>\n"
                                    "block drop in quick from <blocked>\n",
                "Missing PF direction");
        live = outbound + inbound;
    }
}
}

int main() {
    using namespace blocker;
    char dir[] = "/tmp/pbl-firewall-XXXXXX";
    require(mkdtemp(dir), "Create fixture");
    for (std::string address : {"192.0.2.5", "2001:db8::5"}) {
        MacOSWebsite site({"test", "website", address, 501}, dir);
        auto any = address.find(':') == std::string::npos ? "0.0.0.0/0" : "::/0";
        for (const auto& initial : {std::string(), outbound, inbound}) {
            changes.clear();
            live = initial;
            site.block();
            require(hostsBlocked && live == outbound + inbound && changes.size() == 4,
                    "Install or repair both directions");
            require(changes[2] == Args{"/sbin/pfctl", "-k", any, "-k", address} &&
                        changes[3] == Args{"/sbin/pfctl", "-k", address},
                    "Remove only matching states");
            changes.clear();
            site.block();
            require(changes.size() == 1 && changes[0].at(6) == "replace", "Refresh only the table");
        }
        site.unblock();
        site.unblock();
        require(!hostsBlocked && live.empty() && fs::is_empty(dir), "Restore on repeated unblock");
    }
    fs::remove(dir);
    std::cout << "PASS isolated IPv4 and IPv6 rule repair, state removal and restoration\n";
}
