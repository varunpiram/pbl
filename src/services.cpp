#include "services.hpp"
#include "config.h"
#include <fstream>
#include <sstream>

namespace blocker {
Catalog::Catalog(const fs::path& path) {
    std::ifstream file(path);
    std::string line, group, name;
    while (std::getline(file, line)) {
        std::istringstream fields(line);
        if (!(fields >> group) || group.starts_with('#'))
            continue;
        while (fields >> name) {
            groups[group].insert(name);
            auto [it, inserted] = owners.emplace(name, group);
            if (!inserted && it->second != group)
                it->second.clear(); // A shared domain cannot identify a service.
        }
    }
    // Only explicitly listed gateways need IP lookups. Catalogs can have hundreds of aliases.
    std::ifstream extra(path.parent_path() / "endpoints.txt");
    while (std::getline(extra, line))
        if (!line.empty() && !line.starts_with('#'))
            endpoints.insert(line);
}

const Catalog& services() {
    static const Catalog catalog(PBL_BACKEND_BUNDLE "/Contents/Resources/services/domains.txt");
    return catalog;
}

static std::string parent(const std::string& name) {
    auto dot = name.find('.');
    return dot == std::string::npos ? "" : name.substr(dot + 1);
}

Domains Catalog::domains(const std::string& host) const {
    if (isIPAddress(host))
        return {};
    auto root = host.starts_with("www.") ? host.substr(4) : host;
    if (root.find('.') == std::string::npos || root.starts_with('.') || root.ends_with('.') ||
        root.find("..") != std::string::npos)
        return {};
    for (auto name = root; !name.empty(); name = parent(name)) {
        auto it = owners.find(name);
        if (it == owners.end())
            continue;
        if (it->second.empty())
            break;
        auto result = groups.at(it->second);
        result.insert(root);
        return result;
    }
    return {root};
}

bool matchesDomain(const Domains& domains, const std::string& host) {
    for (auto name = host; !name.empty(); name = parent(name))
        if (domains.contains(name))
            return true;
    return false;
}

WebsiteCoverage Catalog::coverage(const std::string& host) const {
    auto names = websiteHosts(host);
    Domains all(names.begin(), names.end()), extra;
    auto group = domains(host);
    for (const auto& domain : group) {
        all.insert(domain);
        all.insert("www." + domain);
    }
    for (const auto& endpoint : endpoints)
        if (matchesDomain(group, endpoint) && endpoint != names.front() &&
            endpoint != names.back()) {
            all.insert(endpoint);
            extra.insert(endpoint);
        }
    return {{all.begin(), all.end()}, std::move(extra)};
}
}
