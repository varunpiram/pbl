#include "observations.hpp"
#include <algorithm>
#include <arpa/inet.h>
#include <arpa/nameser.h>
#include <resolv.h>

namespace blocker {
namespace {
using Bytes = std::span<const unsigned char>;

unsigned word(Bytes data, size_t i) {
    return (unsigned(data[i]) << 8) | data[i + 1];
}

std::string lower(std::string name) {
    for (char& c : name)
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
    return name;
}

std::string publicAddress(Bytes ip) {
    if (ip.size() == 4) {
        auto a = ip[0], b = ip[1];
        if (!a || a == 10 || a == 127 || a >= 224 || (a == 169 && b == 254) ||
            (a == 172 && b >= 16 && b < 32) || (a == 192 && b == 168) ||
            (a == 100 && b >= 64 && b < 128) || (a == 198 && (b == 18 || b == 19)))
            return {};
    } else if (ip.size() != 16 || (ip[0] & 0xe0) != 0x20)
        return {};
    char address[INET6_ADDRSTRLEN];
    if (!inet_ntop(ip.size() == 4 ? AF_INET : AF_INET6, ip.data(), address, sizeof(address)))
        return {};
    return address;
}
}

std::string dnsFilter(const std::string& localAddress) {
    return "(src host " + localAddress + " and udp dst port 53) or (dst host " + localAddress +
           " and udp src port 53)";
}

void Observations::expire(Timestamp now) {
    std::erase_if(pending, [&](const auto& entry) {
        return entry.second <= now;
    });
    for (auto& [id, cache] : recent)
        std::erase_if(cache, [&](const auto& entry) {
            return entry.second <= now;
        });
    std::erase_if(recent, [&](const auto& entry) {
        return entry.second.empty() || !targets.contains(entry.first);
    });
}

// Input is an IP datagram from a non-promiscuous, DNS-only capture.
// Ignore fragments, incomplete records and unrecognized encapsulations.
void Observations::receive(Bytes ip, Timestamp now) {
    if (ip.size() < 20)
        return;
    size_t offset, start, length;
    if (ip[0] >> 4 == 4 && ip[9] == 17 && !(word(ip, 6) & 0x3fff)) {
        offset = (ip[0] & 15) * 4;
        if (offset < 20 || word(ip, 2) > ip.size())
            return;
        ip = ip.first(word(ip, 2));
        start = 12;
        length = 4;
    } else if (ip[0] >> 4 == 6 && ip[6] == 17 && word(ip, 4) + 40 <= ip.size()) {
        offset = 40;
        start = 8;
        length = 16;
        ip = ip.first(word(ip, 4) + 40);
    } else
        return;
    if (ip.size() < offset + 8 + 12)
        return;
    auto udp = ip.subspan(offset);
    if (word(udp, 4) != udp.size())
        return;
    bool reply = word(udp, 0) == 53;
    unsigned port = word(udp, reply ? 2 : 0);
    if ((!reply && word(udp, 2) != 53) || port < 1024)
        return;
    auto dns = udp.subspan(8);
    if (word(dns, 4) != 1 || (word(dns, 2) & 0xfa0f) != (reply ? 0x8000u : 0u))
        return;
    ns_msg msg;
    ns_rr question;
    if (ns_initparse(dns.data(), dns.size(), &msg) < 0 ||
        ns_parserr(&msg, ns_s_qd, 0, &question) < 0 || ns_rr_class(question) != ns_c_in)
        return;
    int type = ns_rr_type(question);
    if (type != ns_t_a && type != ns_t_aaaa)
        return;
    auto name = lower(ns_rr_name(question));
    if (!std::ranges::any_of(targets, [&](const auto& entry) {
            return matchesDomain(entry.second, name);
        }))
        return;
    auto addr = [&](bool second) {
        return std::string(reinterpret_cast<const char*>(ip.data() + start + (second ? length : 0)),
                           length);
    };
    Query key{addr(reply), addr(!reply), port, word(dns, 0), name, type};
    if (!reply) {
        if (pending.size() < 512)
            pending[key] = now + 10;
        return;
    }
    auto query = pending.find(key);
    if (query == pending.end() || query->second <= now)
        return;
    pending.erase(query);
    std::string owner = name;
    for (int i = 0; i < ns_msg_count(msg, ns_s_an); ++i) {
        ns_rr rr;
        if (ns_parserr(&msg, ns_s_an, i, &rr) < 0)
            return;
        if (ns_rr_class(rr) != ns_c_in || lower(ns_rr_name(rr)) != owner)
            continue;
        if (ns_rr_type(rr) == ns_t_cname) {
            char alias[NS_MAXDNAME];
            int n = ns_name_uncompress(dns.data(), dns.data() + dns.size(), ns_rr_rdata(rr), alias,
                                       sizeof(alias));
            if (n < 0 || n != ns_rr_rdlen(rr))
                return;
            owner = lower(alias);
            continue;
        }
        if (ns_rr_type(rr) != type || ns_rr_rdlen(rr) != (type == ns_t_a ? 4 : 16))
            continue;
        auto address = publicAddress({ns_rr_rdata(rr), size_t(ns_rr_rdlen(rr))});
        if (address.empty())
            continue;
        for (const auto& [id, domains] : targets) {
            if (!matchesDomain(domains, name))
                continue;
            auto& cache = recent[id];
            if (cache.size() < 128 || cache.contains(address))
                cache[address] = now + 3600;
        }
    }
}
}
