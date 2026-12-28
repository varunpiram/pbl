#pragma once
#include "services.hpp"
#include <span>

namespace blocker {
// Keep only outstanding matching questions and a bounded, short-lived set of public addresses.
class Observations {
  public:
    std::map<std::string, Domains> targets;
    std::map<std::string, AddressCache> recent;
    void receive(std::span<const unsigned char> packet, Timestamp now);
    void expire(Timestamp now);

  private:
    using Query = std::tuple<std::string, std::string, unsigned, unsigned, std::string, int>;
    std::map<Query, Timestamp> pending;
};

std::string dnsFilter(const std::string& localAddress);
void observeServices();
}
