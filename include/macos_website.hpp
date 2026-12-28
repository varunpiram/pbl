#pragma once
#include "dns.hpp"

namespace blocker {
std::string repairedPFConfig(const std::string& config);

class MacOSWebsite final : public Resource {
  public:
    MacOSWebsite(ResourceDefinition, fs::path state);
    void block() override;
    void unblock() override;
    void includeRecent(const AddressCache&);

  private:
    void install(const AddressCache& previous, const AddressCache& addresses);
    ResourceDefinition definition_;
    fs::path state_;
};
}
