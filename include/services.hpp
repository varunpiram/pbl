#pragma once
#include "dns.hpp"
#include <set>

namespace blocker {
using Domains = std::set<std::string>;

struct Catalog {
    explicit Catalog(const fs::path& file);
    Domains domains(const std::string& host) const;
    std::map<std::string, Domains> groups;
    std::map<std::string, std::string> owners;
};

const Catalog& services();
bool matchesDomain(const Domains&, const std::string& host);
std::vector<std::string> blockedHosts(const ResourceDefinition&);
}
