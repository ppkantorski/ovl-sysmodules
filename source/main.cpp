#define TESLA_INIT_IMPL
#include <exception_wrap.hpp>
#include "gui_main.hpp"

class OverlaySysmodules : public tsl::Overlay {
  public:
    OverlaySysmodules() {}
    ~OverlaySysmodules() {}

    // Switch 2: no pm:shell (plugins are started and stopped through HEN, see gui_main.cpp).
    // Every lookup there goes through HEN's one SM session, so a service it can't serve is
    // never asked for.
    void initServices() override {
#if !defined(__SWITCH2__)
        pmshellInitialize();
#endif
    }

    void exitServices() override {
#if !defined(__SWITCH2__)
        pmshellExit();
#endif
    }

    std::unique_ptr<tsl::Gui> loadInitialGui() override {
        return std::make_unique<GuiMain>();
    }
};

int main(int argc, char** argv) {
    return tsl::loop<OverlaySysmodules>(argc, argv);
}