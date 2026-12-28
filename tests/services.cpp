#include "observations.hpp"
#include "storage.hpp"
#include <iostream>
#include <algorithm>
#include <pcap/pcap.h>

using namespace blocker;
using Packet = std::vector<unsigned char>;

// Synthetic UDP DNS datagrams. No sockets, resolver, or live packet capture.
static Packet packet(std::string name, Packet answer = {}, bool v6 = false, bool alias = false) {
    bool reply = !answer.empty();
    size_t offset = v6 ? 40 : 20;
    Packet data(offset + 8 + 12);
    auto put = [&](size_t i, unsigned value) {
        data[i] = value >> 8;
        data[i + 1] = value;
    };
    data[0] = v6 ? 0x60 : 0x45;
    data[v6 ? 6 : 9] = 17;
    data[offset - (v6 ? 17 : 5)] = reply ? 2 : 1;
    data[offset - 1] = reply ? 1 : 2;
    put(offset, reply ? 53 : 40123);
    put(offset + 2, reply ? 40123 : 53);
    put(offset + 8, 1234);
    put(offset + 10, reply ? 0x8180 : 0x0100);
    put(offset + 12, 1);
    put(offset + 14, reply ? (alias ? 2 : 1) : 0);
    for (size_t i = 0; i < name.size();) {
        auto end = name.find('.', i);
        auto label = name.substr(i, end - i);
        data.push_back(label.size());
        data.insert(data.end(), label.begin(), label.end());
        i += label.size() + 1;
    }
    unsigned char type = v6 ? 28 : 1;
    data.insert(data.end(), {0, 0, type, 0, 1});
    if (reply) {
        unsigned char owner = 12;
        if (alias) {
            data.insert(data.end(), {0xc0, 12, 0, 5, 0, 1, 0, 0, 0, 60, 0, 5});
            owner = data.size() - offset - 8;
            data.insert(data.end(), {3, 'c', 'd', 'n', 0});
        }
        data.insert(data.end(), {0xc0, owner, 0, type, 0, 1, 0, 0, 0, 60, 0,
                                 static_cast<unsigned char>(answer.size())});
        data.insert(data.end(), answer.begin(), answer.end());
    }
    put(offset + 4, data.size() - offset);
    put(v6 ? 4 : 2, v6 ? data.size() - 40 : data.size());
    return data;
}

// Compile and run the actual capture filter without opening any network device.
static void testFilter() {
    auto handle = pcap_open_dead(DLT_RAW, 4608);
    require(handle, "Create offline filter");
    auto filter = dnsFilter("0.0.0.1") + " or " + dnsFilter("::1");
    bpf_program program{};
    require(pcap_compile(handle, &program, filter.c_str(), 1, PCAP_NETMASK_UNKNOWN) == 0,
            "Compile DNS filter");
    auto passes = [&](const Packet& data) {
        pcap_pkthdr h{};
        h.len = h.caplen = data.size();
        return pcap_offline_filter(&program, &h, data.data()) != 0;
    };
    for (bool v6 : {false, true}) {
        auto query = packet("service.example", {}, v6);
        require(passes(query) && passes(packet("service.example", Packet(v6 ? 16 : 4), v6)),
                "Allow local DNS queries and replies");
        query[(v6 ? 40 : 20) + 3] = 54;
        require(!passes(query), "Exclude other traffic");
        query[(v6 ? 40 : 20) + 3] = 53;
        query[v6 ? 23 : 15] = 4;
        require(!passes(query), "Exclude other clients");
    }
    pcap_freecode(&program);
    pcap_close(handle);
}

int main(int argc, char** argv) {
    require(argc == 2, "Expected catalog path");
    testFilter();
    Catalog catalog(argv[1]);
    auto group = catalog.domains("www.discord.com");
    require(group.contains("discord.gg") && group.contains("discord.media") &&
                catalog.domains("gateway.discord.gg").contains("discord.com"),
            "Cross-domain service mapping");
    require(catalog.domains("com").empty() && catalog.domains("127.0.0.1").empty() &&
                catalog.domains("x.com").contains("twitter.com") &&
                catalog.domains("unknown.example") == Domains{"unknown.example"} &&
                !matchesDomain(group, "notdiscord.gg") &&
                !matchesDomain(group, "discord.gg.example"),
            "Generic mapping and label boundaries");
    auto coverage = catalog.coverage("discord.com");
    Domains names(coverage.hosts.begin(), coverage.hosts.end());
    require(names.contains("discord.gg") && names.contains("www.discord.media") &&
                names.contains("gateway.discord.gg") &&
                coverage.endpoints == Domains{"gateway.discord.gg"} &&
                catalog.coverage("discord.gg").endpoints == coverage.endpoints &&
                catalog.coverage("gateway.discord.gg").endpoints.empty(),
            "Static service aliases and gateway lookup require no monitoring opt-in");
    auto other = catalog.coverage("x.com");
    require(std::ranges::find(other.hosts, "twitter.com") != other.hosts.end() &&
                other.endpoints.empty() && catalog.coverage("notdiscord.gg").hosts.size() == 2 &&
                catalog.coverage("192.0.2.1").hosts == websiteHosts("192.0.2.1"),
            "Keep coverage scoped to the selected service");
    Observations data;
    data.targets = {{"chat", group}, {"other", catalog.domains("reddit.com")}};
    auto host = "Gateway.Discord.GG";
    auto query = packet(host);
    auto reply = packet(host, {192, 0, 2, 9}, false, true);
    data.receive(reply, 1);
    data.receive(query, 2);
    auto wrong = reply;
    wrong[29]++;
    data.receive(wrong, 3);
    for (size_t n = 0; n < reply.size(); ++n)
        data.receive(std::span(reply).first(n), 3);
    data.receive(reply, 13);
    require(data.recent.empty(), "Reject unsolicited, mismatched, truncated and stale replies");
    for (auto ip : {Packet{127, 0, 0, 1}, Packet{192, 168, 1, 1}, Packet{169, 254, 1, 1}}) {
        data.receive(query, 14);
        data.receive(packet(host, ip), 15);
    }
    require(data.recent.empty(), "Never learn local or private targets");
    data.receive(query, 16);
    data.receive(reply, 17);
    require(data.recent.size() == 1 && data.recent.at("chat").contains("192.0.2.9"),
            "Match case-insensitively through a CNAME without expanding the alias");
    auto voice = "voice-123.discord.media";
    Packet ip6{0x20, 1, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 5};
    data.receive(packet(voice, {}, true), 30);
    data.receive(packet(voice, ip6, true), 31);
    data.expire(3617);
    require(data.recent.at("chat").size() == 1 && data.recent.at("chat").contains("2001:db8::5"),
            "Observe IPv6 and age out old endpoints");
    data.targets.clear();
    data.expire(3618);
    require(data.recent.empty(), "Forget removed service");
    std::cout << "PASS service grouping, DNS pairing, IPv4, IPv6, alias, expiry and rejection\n";
}
