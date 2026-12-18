#include "WebViewTweaks.h"

#if JUCE_IOS
 #import <WebKit/WebKit.h>

bool WebViewTweaks::apply (juce::WebBrowserComponent& browser) {
    // JUCE keeps the WKWebView in a UIViewComponent child of the browser.
    for (auto* child : browser.getChildren()) {
        if (auto* holder = dynamic_cast<juce::UIViewComponent*> (child)) {
            if (auto* view = (UIView*) holder->getView(); [view isKindOfClass: [WKWebView class]]) {
                auto* web = (WKWebView*) view;
                if (@available (iOS 14.5, *))
                    web.configuration.preferences.textInteractionEnabled = NO; // shared with the live page
                return true;
            }
        }
    }
    return false;
}
#else
bool WebViewTweaks::apply (juce::WebBrowserComponent&) { return true; }
#endif
