#pragma once

#include <juce_gui_extra/juce_gui_extra.h>

/**
 * WebViewTweaks - native settings for the editor's web view that JUCE doesn't expose.
 *
 * iOS: turns off WebKit's text interaction, so a double-tap-and-hold no longer brings up the
 * magnifier loupe (the page has no text to select anyway). Elsewhere it does nothing.
 */
namespace WebViewTweaks {
    /** Returns false if the native web view isn't there yet (try again later). */
#if JUCE_IOS
    bool apply (juce::WebBrowserComponent& browser);
#else
    inline bool apply (juce::WebBrowserComponent&) { return true; }
#endif
}
