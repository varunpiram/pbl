#pragma once
#include "dns.hpp"
#include <set>

namespace blocker {
using Domains = std::set<std::string>;

struct WebsiteCoverage {
    std::vector<std::string> hosts;
    Domains endpoints;
};

struct Catalog {
    explicit Catalog(const fs::path& file);
    Domains domains(const std::string& host) const;
    WebsiteCoverage coverage(const std::string& host) const;
    Domains endpoints;
    std::map<std::string, Domains> groups;
    std::map<std::string, std::string> owners;
};

const Catalog& services();
bool matchesDomain(const Domains&, const std::string& host);
}
