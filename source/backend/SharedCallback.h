#pragma once

#include <functional>
#include <juce_core/juce_core.h>

/**
 * A callback the audio thread calls while the message thread may be setting or clearing it, as an
 * editor does when it opens or closes. Calling it uses a copy, so the lock is never held during the call.
 */
class SharedCallback {
public:
    SharedCallback() = default;
    SharedCallback (const SharedCallback& other) : callback (other.copy()) {}
    SharedCallback& operator= (const SharedCallback&) = delete;
    SharedCallback& operator= (std::function<void()> next) {
        const juce::ScopedLock sl (lock);
        callback.swap (next); // the old one is destroyed after the lock is released
        return *this;
    }

    explicit operator bool() const {
        const juce::ScopedLock sl (lock);
        return callback != nullptr;
    }

    void operator()() const {
        if (const auto current = copy()) current();
    }

private:
    std::function<void()> copy() const {
        const juce::ScopedLock sl (lock);
        return callback;
    }

    juce::CriticalSection lock;
    std::function<void()> callback;
};
