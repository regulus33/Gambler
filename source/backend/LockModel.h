#pragma once

#include "InternalState.h"
#include "Locks.h"
#include "../synth/SynthParams.h"

#include <map>
#include <vector>

/**
 * LockModel - the lock lanes as the user edits them (message thread only).
 *
 * Lanes are plain `lock_` properties in InternalState, so sequence presets and the session carry
 * them and an older preset (without them) clears them:
 *   lock_count, lock_write, lock_next_uid
 *   lock_<i>_uid, _target ("synth:<param id>" or "cc:<number>"), _length, _snap, _on, _linked,
 *   _min, _max, _cells (Locks::encodeCells)
 *
 * After every change, and after a preset or session loads, sync() stores what the audio thread
 * recorded and publishes a fresh copy to it.
 */
class LockModel {
public:
    LockModel (InternalState& s, Locks::Engine& e) : state (s), engine (e) {
        rng.s = (std::uint32_t) juce::Random::getSystemRandom().nextInt() | 1u;
    }

    // The standalone has the built-in synth to lock; the plugins only have MIDI CCs.
    void setHasSynth (bool has) { hasSynth = has; publish(); }
    bool synthTargets() const { return hasSynth; }

    int count() const { return juce::jlimit (0, Locks::kMaxLanes, (int) state.getProperty (kCount, 0)); }
    float write() const { return juce::jlimit (0.05f, 1.0f, (float) (double) state.getProperty (kWrite, 1.0)); }

    void setWrite (float k) {
        state.setProperty (kWrite, (double) juce::jlimit (0.05f, 1.0f, k));
        publish();
    }

    /** Adds a lane with a random target and a random line; returns its uid, or 0 when full. */
    int add (const juce::String& target = {}) {
        sync();
        const int i = count();
        if (i >= Locks::kMaxLanes) return 0;
        const int uid = juce::jmax (1, (int) state.getProperty (kNextUid, 1));
        state.setProperty (kNextUid, uid + 1);
        const auto t = target.isNotEmpty() ? target : randomTarget();
        const bool cc = t.startsWith ("cc:");
        static constexpr int lengths[] = { 16, 16, 12, 8, 6, 5 };
        prop (i, "uid", uid);
        prop (i, "target", t);
        prop (i, "length", lengths[(int) (rng.next() * 6.0f) % 6]);
        prop (i, "snap", rng.next() < 0.25f);
        prop (i, "on", true);
        prop (i, "linked", true);
        prop (i, "min", cc ? 0.0 : 0.2);
        prop (i, "max", cc ? 1.0 : 0.8);
        state.setProperty (kCount, i + 1);
        rollAt (i);
        publish();
        return uid;
    }

    bool remove (int uid) {
        sync();
        const int i = indexOf (uid), n = count();
        if (i < 0) return false;
        for (int j = i; j < n - 1; ++j)
            for (auto* f : kFields) prop (j, f, get (j + 1, f));
        for (auto* f : kFields) state.removeProperty (id (n - 1, f));
        state.setProperty (kCount, n - 1);
        publish();
        return true;
    }

    /** One setting: target, length, snap, on, linked, min or max. */
    bool set (int uid, const juce::String& field, const juce::var& value) {
        sync();
        const int i = indexOf (uid);
        if (i < 0) return false;
        if (field == "target") {
            const auto t = value.toString();
            if (! (t.startsWith ("synth:") || t.startsWith ("cc:"))) return false;
            prop (i, "target", t);
        } else if (field == "length") prop (i, "length", juce::jlimit (1, Locks::kMaxSteps, (int) value));
        else if (field == "snap" || field == "on" || field == "linked") prop (i, field.toRawUTF8(), (bool) value);
        else if (field == "min" || field == "max") prop (i, field.toRawUTF8(), juce::jlimit (0.0, 1.0, (double) value));
        else return false;
        publish();
        return true;
    }

    /** Drawing: cells from `from` on get `values` (0..1). */
    bool draw (int uid, int from, const juce::Array<juce::var>& values) {
        sync();
        const int i = indexOf (uid);
        if (i < 0) return false;
        std::array<float, Locks::kCells> cells {};
        decode (i, cells);
        for (int k = 0; k < values.size(); ++k) {
            const int c = from + k;
            if (c >= 0 && c < Locks::kCells) cells[(size_t) c] = juce::jlimit (0.0f, 1.0f, (float) (double) values[k]);
        }
        prop (i, "cells", Locks::encodeCells (cells.data(), Locks::kCells));
        publish();
        return true;
    }

    /** A new random line now (the lane's dice). */
    bool roll (int uid) {
        sync();
        const int i = indexOf (uid);
        if (i < 0) return false;
        rollAt (i);
        publish();
        return true;
    }

    /** Stores what the audio thread recorded, then hands it a fresh copy. */
    void sync() {
        std::map<int, std::vector<Locks::Write>> byUid;
        engine.takeWrites ([&] (int uid, int cell, float v) { byUid[uid].push_back ({ uid, cell, v }); });
        for (auto& [uid, writes] : byUid) {
            const int i = indexOf (uid);
            if (i < 0) continue;
            std::array<float, Locks::kCells> cells {};
            decode (i, cells);
            for (const auto& w : writes)
                if (w.cell >= 0 && w.cell < Locks::kCells) cells[(size_t) w.cell] = w.value;
            prop (i, "cells", Locks::encodeCells (cells.data(), Locks::kCells));
        }
        if (! byUid.empty()) publish();
    }

    /** After a preset or session load: drops what was recorded into the lanes it replaced. */
    void reload() {
        engine.takeWrites ([] (int, int, float) {});
        publish();
    }

    /** Hands the audio thread a fresh copy. */
    void publish() {
        auto& set = engine.lanes.writeBuffer();
        set.count = count();
        set.write = write();
        set.applied = engine.consumed();
        for (int i = 0; i < set.count; ++i) {
            auto& l = set.lanes[(size_t) i];
            l.uid = (int) get (i, "uid");
            resolve (get (i, "target").toString(), l.kind, l.target);
            l.length = juce::jlimit (1, Locks::kMaxSteps, (int) get (i, "length", 16));
            l.snap = (bool) get (i, "snap", false);
            l.on = (bool) get (i, "on", true);
            l.linked = (bool) get (i, "linked", true);
            l.min = (float) (double) get (i, "min", 0.0);
            l.max = (float) (double) get (i, "max", 1.0);
            decode (i, l.cells);
        }
        engine.lanes.publish();
    }

    /** The lanes for the UI. */
    juce::var toVar() const {
        juce::Array<juce::var> lanes;
        for (int i = 0; i < count(); ++i) {
            auto* o = new juce::DynamicObject();
            const int uid = (int) get (i, "uid");
            o->setProperty ("uid", uid);
            o->setProperty ("target", get (i, "target"));
            o->setProperty ("length", juce::jlimit (1, Locks::kMaxSteps, (int) get (i, "length", 16)));
            for (auto* f : { "snap", "on", "linked" }) o->setProperty (f, (bool) get (i, f, f[0] != 's'));
            o->setProperty ("min", get (i, "min", 0.0));
            o->setProperty ("max", get (i, "max", 1.0));
            o->setProperty ("cells", get (i, "cells"));
            Locks::Kind kind; int target;
            resolve (get (i, "target").toString(), kind, target);
            o->setProperty ("live", kind != Locks::Kind::None); // a synth lane in a plugin does nothing
            if (engine.recordingUid (i) == uid) {
                std::array<float, Locks::kCells> ghost {};
                for (int c = 0; c < Locks::kCells; ++c) ghost[(size_t) c] = engine.ghost (i, c);
                o->setProperty ("ghost", Locks::encodeCells (ghost.data(), Locks::kCells));
            }
            lanes.add (juce::var (o));
        }
        auto* locks = new juce::DynamicObject();
        locks->setProperty ("lanes", lanes);
        locks->setProperty ("write", write());
        locks->setProperty ("max", Locks::kMaxLanes);
        locks->setProperty ("maxSteps", Locks::kMaxSteps);
        locks->setProperty ("cellsPerStep", Locks::kCellsPerStep);
        locks->setProperty ("synthTargets", hasSynth);
        return juce::var (locks);
    }

    int indexOf (int uid) const {
        for (int i = 0; i < count(); ++i)
            if ((int) get (i, "uid") == uid) return i;
        return -1;
    }

    // Synth parameters a random lane may pick (not the volume or the scene slider: too drastic).
    static bool randomPick (const juce::String& id) {
        return id != SynthParams::ID::VOLUME && id != SynthParams::ID::SCENE;
    }

private:
    static inline const juce::Identifier kCount { "lock_count" }, kWrite { "lock_write" }, kNextUid { "lock_next_uid" };
    static constexpr const char* kFields[] = { "uid", "target", "length", "snap", "on", "linked", "min", "max", "cells" };

    static juce::Identifier id (int i, const char* field) { return juce::Identifier ("lock_" + juce::String (i) + "_" + field); }
    juce::var get (int i, const char* field, const juce::var& fallback = {}) const { return state.getProperty (id (i, field), fallback); }
    void prop (int i, const char* field, const juce::var& v) { state.setProperty (id (i, field), v); }

    void decode (int i, std::array<float, Locks::kCells>& cells) const {
        Locks::decodeCells (get (i, "cells").toString(), cells.data(), 0.5f);
    }

    void resolve (const juce::String& t, Locks::Kind& kind, int& target) const {
        kind = Locks::Kind::None;
        target = 0;
        if (t.startsWith ("cc:")) {
            kind = Locks::Kind::Cc;
            target = juce::jlimit (0, 127, t.fromFirstOccurrenceOf (":", false, false).getIntValue());
        } else if (t.startsWith ("synth:") && hasSynth) {
            const auto pid = t.fromFirstOccurrenceOf (":", false, false);
            const auto& targets = SynthParams::modTargets();
            for (size_t k = 0; k < targets.size() && (int) k < Locks::kMaxSynthTargets; ++k)
                if (targets[k].id == pid && pid != SynthParams::ID::SCENE) { kind = Locks::Kind::Synth; target = (int) k; }
        }
    }

    juce::String randomTarget() {
        juce::StringArray used;
        for (int i = 0; i < count(); ++i) used.add (get (i, "target").toString());
        juce::StringArray pool;
        if (hasSynth) {
            for (const auto& t : SynthParams::modTargets())
                if (randomPick (t.id)) pool.add ("synth:" + t.id);
        } else {
            for (int cc : { 74, 71, 1, 73, 72, 10, 91, 93, 11, 75, 76, 77 }) pool.add ("cc:" + juce::String (cc));
        }
        juce::StringArray fresh;
        for (const auto& t : pool)
            if (! used.contains (t)) fresh.add (t);
        const auto& from = fresh.isEmpty() ? pool : fresh;
        return from[juce::jmin (from.size() - 1, (int) (rng.next() * (float) from.size()))];
    }

    void rollAt (int i) {
        Locks::Lane l;
        l.length = juce::jlimit (1, Locks::kMaxSteps, (int) get (i, "length", 16));
        l.snap = (bool) get (i, "snap", false);
        l.min = (float) (double) get (i, "min", 0.0);
        l.max = (float) (double) get (i, "max", 1.0);
        std::array<float, Locks::kCells> cells {};
        decode (i, cells);
        Locks::randomLine (l, rng, cells.data());
        prop (i, "cells", Locks::encodeCells (cells.data(), Locks::kCells));
    }

    InternalState& state;
    Locks::Engine& engine;
    Locks::Rng rng;
    bool hasSynth = false;
};
