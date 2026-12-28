#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace blocker {
namespace fs = std::filesystem;

struct ResourceDefinition {
    std::string id, type, target;
    unsigned user = 0;
    // The existing optional policy field stores an app signature or the
    // DNS monitoring opt-in. Static catalog coverage is always enabled.
    std::string requirement = {};

    bool monitorsDNS() const {
        return type == "website" && requirement == "related";
    }
};

class Resource {
  public:
    virtual ~Resource();
    virtual void block() = 0;
    virtual void unblock() = 0;
};

class Action {
  public:
    virtual ~Action();
    virtual bool blocks() const = 0;
    virtual void execute(Resource&) const = 0;
};

class Block final : public Action {
  public:
    bool blocks() const override;
    void execute(Resource&) const override;
};

class Unblock final : public Action {
  public:
    bool blocks() const override;
    void execute(Resource&) const override;
};
}
