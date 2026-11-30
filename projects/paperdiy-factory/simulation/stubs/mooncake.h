#pragma once
#include <string>
namespace mooncake {
class AppAbility {
    struct Info { std::string name; } info;
public:
    virtual ~AppAbility() = default;
    virtual void onCreate() {}
    virtual void onOpen() {}
    virtual void onRunning() {}
    Info& setAppInfo() { return info; }
    void open() { onOpen(); }
};
}
