// kit::quietWindowsUnder (kit_editor.hpp), macOS.
//
// JUCE 8.0.14's windows all watch mouse moves (a tracking area each), also under another window. A move over a menu
// reaches the menu, then the plugin's window beneath it, which reports the mouse gone by sending a move to
// MouseInputSource::offscreenMousePos, (-10, -10) (NSViewComponentPeer::redirectMouseMove). That is taken from the
// window's own corner, so it is a real place on the screen; when the menu covers it, the menu lights the row there,
// at every move, until its own timer puts the highlight right. Logged in Live: 530 such jumps in one opening of the
// H3000's list, all to one row. So the other windows' tracking areas are taken away while a menu is open.
#include "kit_editor.hpp"
#include <algorithm>
#include <vector>
#import <AppKit/AppKit.h>

namespace kit {
namespace {

std::vector<juce::Component*>& openMenus() {
    static std::vector<juce::Component*> menus;
    return menus;
}

template <typename F>
void eachWindowUnder(F&& f) {
    for (int i = 0; i < juce::ComponentPeer::getNumPeers(); i++) {
        auto* peer = juce::ComponentPeer::getPeer(i);
        const auto& menus = openMenus();
        if (std::find(menus.begin(), menus.end(), &peer->getComponent()) == menus.end())
            if (auto* view = (NSView*) peer->getNativeHandle()) f(view);
    }
}

struct MenuWatch final : juce::ComponentListener {   // deletes itself with its menu
    void componentBeingDeleted(juce::Component& menu) override {
        auto& menus = openMenus();
        menus.erase(std::remove(menus.begin(), menus.end(), &menu), menus.end());
        if (menus.empty()) eachWindowUnder([](NSView* view) { [view updateTrackingAreas]; });   // JUCE's puts its area back
        menu.removeComponentListener(this);
        delete this;
    }
};

}  // namespace

void quietWindowsUnder(juce::Component& menu) {
    openMenus().push_back(&menu);
    menu.addComponentListener(new MenuWatch);
    eachWindowUnder([](NSView* view) {
        for (NSTrackingArea* area in [[[view trackingAreas] copy] autorelease]) [view removeTrackingArea:area];
    });
}

}  // namespace kit
