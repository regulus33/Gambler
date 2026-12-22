// CPU use of the engine and the GUI. Build with CMAKE_BUILD_TYPE=Release, then:
//   ./Benchmarks "[cpu]"    engine: MIDI only and with the synth (faster than real time, no audio device)
//   ./Benchmarks "[gui]"    the real editor in a window, playing in real time. Keep the window visible
//                           and the screen unlocked: macOS stops drawing windows nobody can see.
//   GUI_ONLY="playing, Locks" limits it to the cases whose name contains that; GUI_JS='...' runs in the
//   page first, to try a change (e.g. switch a CSS transition off) before making it.
// 100% is one core. GUI figures include WebKit's helper processes, which Activity Monitor lists apart.

#import <WebKit/WebKit.h> // before JUCE: its headers use old Mac names (Point, Component) that JUCE also has

#include <PluginProcessor.h>
#include <bridge/UiBridge.h>
#include <web/WebEditor.h>
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cstdio>
#include <thread>

#include <libproc.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <time.h>

namespace {
    double threadSeconds() { return (double) clock_gettime_nsec_np (CLOCK_THREAD_CPUTIME_ID) * 1.0e-9; }

    double processSeconds (pid_t pid) {
        rusage_info_v2 info {};
        if (pid <= 0 || proc_pid_rusage (pid, RUSAGE_INFO_V2, (rusage_info_t*) &info) != 0) return 0.0;
        mach_timebase_info_data_t base;
        mach_timebase_info (&base);
        return (double) (info.ri_user_time + info.ri_system_time) * base.numer / base.denom * 1.0e-9;
    }

    struct HostTransport : juce::AudioPlayHead {
        bool playing = true;
        double ppq = 0.0, bpm = 120.0;
        juce::Optional<PositionInfo> getPosition() const override {
            PositionInfo p;
            p.setIsPlaying (playing);
            p.setBpm (bpm);
            p.setPpqPosition (ppq);
            return p;
        }
    };

    // An instance with or without the synth. It never opens a MIDI device (only a real standalone does).
    struct Rig {
        static constexpr double rate = 48000.0;
        static constexpr int block = 256;

        explicit Rig (bool withSynth) {
            if (withSynth) juce::PluginHostType::jucePlugInClientCurrentWrapperType = juce::AudioProcessor::wrapperType_Standalone;
            processor = std::make_unique<PluginProcessor>();
            juce::PluginHostType::jucePlugInClientCurrentWrapperType = juce::AudioProcessor::wrapperType_Undefined;
            processor->getState().setLength (16);
            for (int i = 0; i < 16; ++i) processor->getState().setStepNote (i, 0, 48 + (i * 7) % 24);
            processor->setRateAndBufferSizeDetails (rate, block);
            processor->prepareToPlay (rate, block);
            processor->setPlayHead (&transport);
        }
        ~Rig() { processor->setPlayHead (nullptr); }

        void set (const juce::String& id, float value) {
            auto* p = dynamic_cast<juce::RangedAudioParameter*> (processor->getAPVTS().getParameter (id));
            REQUIRE (p != nullptr);
            p->setValueNotifyingHost (p->convertTo0to1 (value));
        }
        void action (const juce::String& name, std::initializer_list<std::pair<const char*, juce::var>> fields = {}) {
            auto* o = new juce::DynamicObject();
            juce::var payload (o);
            for (const auto& [k, v] : fields) o->setProperty (k, v);
            processor->getUiBridge().handleAction (name, payload);
        }
        void lanes (int count) {
            for (int i = 0; i < count; ++i) action ("addLockLane", { { "target", "cc:" + juce::String (20 + i) } });
        }
        void bigPatch (float reverb) {
            set ("synth_mode", 2.0f); // overlap: up to four voices
            set ("osc2_level", 0.8f);
            set ("aenv_r", 1.0f);
            set ("dly_mix", 0.3f);
            set ("rev_mix", 0.4f);
            set ("rev_type", reverb);
        }
        void runBlock() {
            audio.clear();
            midi.clear();
            processor->processBlock (audio, midi);
            if (transport.playing) transport.ppq += block / rate * transport.bpm / 60.0;
        }

        HostTransport transport;
        std::unique_ptr<PluginProcessor> processor;
        juce::AudioBuffer<float> audio { 2, block };
        juce::MidiBuffer midi;
    };

    void measureEngine (const char* name, Rig& rig, double seconds = 20.0) {
        const int blocks = (int) (seconds * Rig::rate / Rig::block);
        for (int i = 0; i < 400; ++i) rig.runBlock();
        double best = 1.0e9;
        std::vector<double> times;
        for (int pass = 0; pass < 3; ++pass) {
            std::vector<double> t;
            t.reserve ((size_t) blocks);
            const double from = threadSeconds();
            for (int i = 0; i < blocks; ++i) {
                const double t0 = threadSeconds();
                rig.runBlock();
                t.push_back (threadSeconds() - t0);
                if (i % 200 == 199) rig.processor->getUiBridge().flush(); // stores Roll's notes, as the timer does
            }
            const double total = threadSeconds() - from;
            if (total < best) { best = total; times = std::move (t); }
        }
        std::sort (times.begin(), times.end());
        const double deadline = Rig::block / Rig::rate;
        std::printf ("  %-44s %6.3f%% of a core   slowest 0.1%% of blocks: %5.2f%% of the deadline\n", name,
                     best / seconds * 100.0, times[times.size() * 999 / 1000] / deadline * 100.0);
    }

    WKWebView* findWebView (NSView* view) {
        if ([view isKindOfClass: [WKWebView class]]) return (WKWebView*) view;
        for (NSView* child in view.subviews)
            if (auto* found = findWebView (child)) return found;
        return nil;
    }
    pid_t helperPid (WKWebView* web, NSString* key) {
        @try { return (pid_t) [[web valueForKey: key] intValue]; } @catch (NSException*) { return 0; }
    }
    void pump (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); }
    int evalInt (WKWebView* web, NSString* js) {
        __block int result = -1;
        __block bool done = false;
        [web evaluateJavaScript: js completionHandler: ^(id value, NSError*) {
            if ([value isKindOfClass: [NSNumber class]]) result = [value intValue];
            done = true;
        }];
        for (int i = 0; i < 200 && ! done; ++i) pump (10);
        return result;
    }
}

TEST_CASE ("Engine CPU", "[.][cpu]") {
    pthread_set_qos_class_self_np (QOS_CLASS_USER_INTERACTIVE, 0);
    std::printf ("\nEngine, 48 kHz, 256-sample blocks\n MIDI only (the plugin formats)\n");
    { Rig r (false); r.transport.playing = false; measureEngine ("transport stopped", r); }
    { Rig r (false); measureEngine ("playing, 1/16 at 120", r); }
    { Rig r (false); r.lanes (8); measureEngine ("playing, 8 CC lock lanes", r); }
    { Rig r (false); r.lanes (8); r.transport.bpm = 240; r.action ("setParam", { { "id", "subdivision" }, { "value", 3 } });
      r.action ("roll", { { "on", true } }); measureEngine ("1/32 at 240, 8 lanes, Roll held", r); }

    std::printf (" With the synth (the standalone)\n");
    { Rig r (true); measureEngine ("synth off, playing", r); }
    { Rig r (true); r.set ("synth_on", 1); r.transport.playing = false;
      for (int i = 0; i < 2000; ++i) r.runBlock(); // the effects sleep after 8 quiet seconds
      measureEngine ("synth on, nothing playing", r); }
    { Rig r (true); r.set ("synth_on", 1); measureEngine ("default patch, playing", r); }
    { Rig r (true); r.set ("synth_on", 1); r.bigPatch (0); measureEngine ("overlap, 2 osc, delay, Drift reverb", r); }
    { Rig r (true); r.set ("synth_on", 1); r.bigPatch (1); measureEngine ("overlap, 2 osc, delay, Abyss reverb", r); }
}

TEST_CASE ("State snapshot cost", "[.][cpu]") {
    pthread_set_qos_class_self_np (QOS_CLASS_USER_INTERACTIVE, 0);
    std::printf ("\nOne full state push (message thread)\n");
    for (bool synth : { false, true }) {
        Rig rig (synth);
        rig.lanes (4);
        auto& bridge = rig.processor->getUiBridge();
        double build = 1e9, json = 1e9;
        int bytes = 0;
        for (int i = 0; i < 60; ++i) {
            const double t0 = threadSeconds();
            const auto snapshot = bridge.buildSnapshot();
            const double t1 = threadSeconds();
            bytes = juce::JSON::toString (snapshot, true).length();
            build = std::min (build, t1 - t0);
            json = std::min (json, threadSeconds() - t1);
        }
        std::printf ("  %-12s build %6.3f ms   to JSON %6.3f ms   %d KB\n", synth ? "with synth" : "MIDI only", build * 1e3, json * 1e3, bytes / 1024);
    }
}

TEST_CASE ("GUI CPU", "[.][gui]") {
    const double seconds = 5.0;
    std::printf ("\nGUI, window open, 1/16 at 120, %% of a core\n  %-28s %7s %7s %7s %7s %7s %11s\n", "", "ours", "page", "GPU", "total", "fps", "events/s");
    for (bool synth : { false, true }) {
        Rig rig (synth);
        rig.lanes (4);
        std::unique_ptr<juce::AudioProcessorEditor> editor (rig.processor->createEditor());
        // count what goes to the page
        auto& bridge = rig.processor->getUiBridge();
        int events = 0;
        auto forward = bridge.onEvent;
        bridge.onEvent = [&] (const juce::Identifier& e, const juce::var& v) { ++events; forward (e, v); };
        editor->addToDesktop (juce::ComponentPeer::windowHasTitleBar);
        editor->setTopLeftPosition (80, 80);
        editor->setVisible (true);
        editor->toFront (true);
        [NSApp activateIgnoringOtherApps: YES];

        std::atomic<bool> stop { false }, playing { false };
        std::thread audio ([&] { // the audio thread, in real time
            auto next = std::chrono::steady_clock::now();
            while (! stop) {
                rig.transport.playing = playing;
                rig.runBlock();
                next += std::chrono::microseconds ((int) (Rig::block / Rig::rate * 1e6));
                std::this_thread::sleep_until (next);
            }
        });
        pump (2500);
        WKWebView* web = findWebView ((__bridge NSView*) editor->getPeer()->getNativeHandle());
        REQUIRE (web != nil);
        const pid_t page = helperPid (web, @"_webProcessIdentifier"), gpu = helperPid (web, @"_gpuProcessIdentifier");

        const auto only = juce::SystemStats::getEnvironmentVariable ("GUI_ONLY", {});
        if (const auto js = juce::SystemStats::getEnvironmentVariable ("GUI_JS", {}); js.isNotEmpty())
            evalInt (web, [NSString stringWithUTF8String: (js + ";1").toRawUTF8()]);

        auto measure = [&] (const char* name, NSString* view, bool play) {
            if (only.isNotEmpty() && ! juce::String (name).contains (only)) return;
            [web evaluateJavaScript: [NSString stringWithFormat: @"document.querySelector('#view-seg button[data-v=\"%@\"]').click()", view] completionHandler: nil];
            playing = play;
            pump (800);
            events = 0;
            const double own = processSeconds (getpid()), p = processSeconds (page), g = processSeconds (gpu);
            const double t0 = juce::Time::getMillisecondCounterHiRes();
            pump ((int) (seconds * 1000));
            const double dt = (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0;
            const double a = (processSeconds (getpid()) - own) / dt * 100, b = (processSeconds (page) - p) / dt * 100, c = (processSeconds (gpu) - g) / dt * 100;
            const int sent = events;
            // frame rate the page can reach, checked afterwards: the probe itself keeps the page drawing
            evalInt (web, @"window.__f=0;window.__r=(window.__r||0)+1;(function(id){(function f(){if(id!==window.__r)return;window.__f++;requestAnimationFrame(f)})()})(window.__r);1");
            const double f0 = juce::Time::getMillisecondCounterHiRes();
            pump (700);
            const int frames = evalInt (web, @"window.__r++;window.__f");
            const double fps = frames / (juce::Time::getMillisecondCounterHiRes() - f0) * 1000.0;
            std::printf ("  %-28s %6.1f%% %6.1f%% %6.1f%% %6.1f%% %7.0f %11.1f\n", name, a, b, c, a + b + c, fps, sent / dt);
            std::fflush (stdout);
        };
        const juce::String kind = synth ? "synth: " : "MIDI: ";
        measure ((kind + "stopped, Scale").toRawUTF8(), @"scale", false);
        measure ((kind + "playing, Scale").toRawUTF8(), @"scale", true);
        measure ((kind + "playing, Melody").toRawUTF8(), @"melody", true);
        measure ((kind + "playing, Locks").toRawUTF8(), @"locks", true);
        if (synth) measure ((kind + "playing, Synth").toRawUTF8(), @"synth", true);
        stop = true;
        audio.join();
        editor.reset();
        pump (200);
    }
}
