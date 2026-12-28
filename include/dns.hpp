#pragma once
#include "schedule.hpp"
#include <functional>
#include <set>
#include <span>

namespace blocker {
using AddressCache = std::map<std::string, Timestamp>;
std::vector<std::string> websiteHosts(const std::string&);
std::string publicAddress(std::span<const unsigned char> ip);
AddressCache resolveAddresses(const std::string&, Timestamp,
                              const std::set<std::string>& endpoints = {});
AddressCache mergeAddresses(AddressCache, const AddressCache&, Timestamp);
AddressCache refreshAddresses(const AddressCache&, const std::function<AddressCache()>&, Timestamp);
bool isIPAddress(const std::string&);
}
