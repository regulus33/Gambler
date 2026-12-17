#pragma once

#include <juce_core/juce_core.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

/**
 * Locks - the parameter-lock lanes (the Locks page).
 *
 * A lane is a line drawn over 1..kMaxSteps steps that moves one target while the sequence plays:
 * a synth parameter (standalone) or a MIDI CC on the output channel. The line is stored as
 * kCellsPerStep values per step, 0..1 of the target's range (a synth knob's normalised range, or
 * CC 0..127). Each lane loops over its own length, counted in sequencer steps from the start, so
 * lanes of different lengths drift against the melody.
 *
 * Snap holds each step's first value for the whole step. Otherwise the value glides between cells.
 *
 * While Roll is held, each linked lane records a new random line at its playhead, like Roll
 * records notes: every cell the playhead passes moves `write` of the way to the new line (1 =
 * replaced). Once a whole pass is written, the next random line starts.
 *
 * Threading: LockModel (message thread) owns the lanes, in InternalState, and publishes a copy
 * through `Engine::lanes` (a triple buffer). The audio thread reads it in Engine::process(), writes
 * what it records into its own copy, and queues the writes for the model to store
 * (Engine::takeWrites).
 */
namespace Locks {

constexpr int kMaxLanes = 8;
constexpr int kMaxSteps = 32;
constexpr int kCellsPerStep = 8;
constexpr int kCells = kMaxSteps * kCellsPerStep;
constexpr int kMaxSynthTargets = 64;

enum class Kind { None = 0, Synth, Cc };

struct Lane {
    int uid = 0;
    Kind kind = Kind::None;
    int target = 0; // Synth: index into SynthParams::modTargets(); Cc: controller number
    int length = 16;
    bool snap = false, on = true, linked = true;
    float min = 0.0f, max = 1.0f; // the range random lines stay inside
    std::array<float, kCells> cells {};

    int cellCount() const noexcept { return juce::jlimit (1, kMaxSteps, length) * kCellsPerStep; }
};

struct Set {
    int count = 0;
    float write = 1.0f;
    int applied = 0; // the recorded writes this copy already holds (Engine::consumed() when it was made)
    std::array<Lane, kMaxLanes> lanes {};
};

// The line's value at `pos` steps (0 <= pos < length).
inline float valueAt (const Lane& l, double pos) noexcept {
    const int n = l.cellCount();
    if (l.snap) return l.cells[(size_t) ((int) std::floor (pos) * kCellsPerStep % n)];
    const double c = pos * kCellsPerStep;
    const int i0 = ((int) std::floor (c) % n + n) % n;
    const int i1 = (i0 + 1) % n;
    const float f = (float) (c - std::floor (c));
    return l.cells[(size_t) i0] + (l.cells[(size_t) i1] - l.cells[(size_t) i0]) * f;
}

// ---- random lines

// A small xorshift: the same on both threads, no allocation.
struct Rng {
    std::uint32_t s = 0x9e3779b9u;
    float next() noexcept { // 0..1
        s ^= s << 13; s ^= s >> 17; s ^= s << 5;
        return (float) (s >> 8) / (float) (1u << 24);
    }
};

/**
 * A random line for `l` (its length, range and Snap) into `out` (cellCount() values).
 * One of three shapes: a wandering walk, ramps up and down, or short spikes from a low line.
 * Points are joined by bent curves; with Snap each step gets its own held value instead.
 */
inline void randomLine (const Lane& l, Rng& rng, float* out) noexcept {
    const int steps = juce::jlimit (1, kMaxSteps, l.length);
    const int n = steps * kCellsPerStep;
    const float lo = juce::jmin (l.min, l.max), hi = juce::jmax (l.min, l.max), span = hi - lo;
    auto inRange = [&] { return lo + rng.next() * span; };

    if (l.snap) { // a value per step, walking so it doesn't only jump about
        float y = inRange();
        for (int s = 0; s < steps; ++s) {
            if (rng.next() < 0.7f) y = juce::jlimit (lo, hi, y + (rng.next() - 0.5f) * 0.9f * span);
            for (int k = 0; k < kCellsPerStep; ++k) out[s * kCellsPerStep + k] = y;
        }
        return;
    }

    struct Pt { float x, y, bend; };
    std::array<Pt, 24> pts {};
    int count = 0;
    const int shape = juce::jmin (2, (int) (rng.next() * 3.0f));
    const int want = juce::jlimit (2, 12, 2 + (int) (rng.next() * (float) juce::jmax (1, steps / 2 + 2)));

    if (shape == 0) { // walk
        float y = inRange();
        for (int i = 0; i < want; ++i) {
            const float x = ((float) i + (i ? (rng.next() - 0.5f) * 0.6f : 0.0f)) * (float) steps / (float) want;
            pts[(size_t) count++] = { x, y, (rng.next() - 0.5f) * 1.2f };
            y = juce::jlimit (lo, hi, y + (rng.next() - 0.5f) * 0.7f * span);
        }
    } else if (shape == 1) { // ramps
        const int m = juce::jmax (2, want / 2);
        bool up = rng.next() < 0.5f;
        for (int i = 0; i < m; ++i) {
            const float y = up ? hi - rng.next() * 0.25f * span : lo + rng.next() * 0.25f * span;
            const float x = ((float) i + (i ? (rng.next() - 0.5f) * 0.5f : 0.0f)) * (float) steps / (float) m;
            pts[(size_t) count++] = { x, y, (rng.next() - 0.5f) * 1.8f };
            up = ! up;
        }
    } else { // spikes: up fast, fall back
        const float base = lo + rng.next() * 0.2f * span;
        pts[(size_t) count++] = { 0.0f, base, 0.0f };
        const int spikes = juce::jlimit (1, juce::jmax (1, steps / 2), want / 3 + 1);
        float x = 0.0f;
        for (int i = 0; i < spikes && count < (int) pts.size() - 3; ++i) {
            x = juce::jmax (x + 1.0f, (float) (int) (rng.next() * (float) steps));
            if (x + 0.7f >= (float) steps) break;
            pts[(size_t) count++] = { x, base, 0.0f };
            pts[(size_t) count++] = { x + 0.12f, hi - rng.next() * 0.3f * span, -0.5f - rng.next() * 0.4f };
            pts[(size_t) count++] = { x + 0.7f, base, 0.0f };
            x += 1.0f;
        }
    }

    // render: each segment bends by t^(2^(3*bend)); the last point joins the first across the loop
    for (int c = 0; c < n; ++c) {
        const float x = (float) c / (float) kCellsPerStep;
        int i = count - 1;
        for (int j = 0; j < count; ++j)
            if (pts[(size_t) j].x <= x) i = j;
        const Pt& a = pts[(size_t) i];
        const bool wrapped = x < pts[0].x;
        const Pt& b = pts[(size_t) ((i + 1) % count)];
        const float x0 = wrapped ? a.x - (float) steps : a.x;
        const float x1 = (i + 1 < count && ! wrapped) ? b.x : b.x + (float) steps;
        const float t = x1 > x0 ? juce::jlimit (0.0f, 1.0f, (x - x0) / (x1 - x0)) : 0.0f;
        const float e = std::pow (t, std::exp2 (a.bend * 3.0f));
        out[c] = juce::jlimit (0.0f, 1.0f, a.y + (b.y - a.y) * e);
    }
}

// ---- storage: two characters per cell, 12 bits (0..4095)

inline constexpr const char* kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

inline juce::String encodeCells (const float* cells, int count) {
    juce::String s;
    s.preallocateBytes ((size_t) count * 2 + 1);
    for (int i = 0; i < count; ++i) {
        const int v = juce::jlimit (0, 4095, (int) std::lround (cells[i] * 4095.0f));
        s << kAlphabet[v >> 6] << kAlphabet[v & 63];
    }
    return s;
}

inline int decodeChar (juce::juce_wchar ch) noexcept {
    if (ch >= 'A' && ch <= 'Z') return ch - 'A';
    if (ch >= 'a' && ch <= 'z') return ch - 'a' + 26;
    if (ch >= '0' && ch <= '9') return ch - '0' + 52;
    return ch == '-' ? 62 : ch == '_' ? 63 : 0;
}

// Fills `cells` (kCells) from `s`; missing cells get `fill`.
inline void decodeCells (const juce::String& s, float* cells, float fill) noexcept {
    auto p = s.getCharPointer();
    for (int i = 0; i < kCells; ++i) {
        if (p.isEmpty()) { cells[i] = fill; continue; }
        const int hi = decodeChar (p.getAndAdvance());
        const int lo = p.isEmpty() ? 0 : decodeChar (p.getAndAdvance());
        cells[i] = (float) (hi * 64 + lo) / 4095.0f;
    }
}

// ---- threading helpers

/** One writer, one reader, always a complete copy; neither side waits. */
template <typename T>
class TripleBuffer {
public:
    T& writeBuffer() noexcept { return buffers[(size_t) back]; }
    void publish() noexcept { back = middle.exchange (back | kFresh) & kIndex; }
    // Reader: picks up the newest published copy; true if there was one.
    bool update() noexcept {
        if ((middle.load() & kFresh) == 0) return false;
        front = middle.exchange (front) & kIndex;
        return true;
    }
    T& read() noexcept { return buffers[(size_t) front]; }

private:
    static constexpr int kIndex = 3, kFresh = 4;
    std::array<T, 3> buffers {};
    std::atomic<int> middle { 1 };
    int front = 0, back = 2;
};

struct Write {
    int uid = 0, cell = 0;
    float value = 0.0f;
};

/**
 * The audio-thread side: evaluates the lanes at the playhead, records while Roll is held, and
 * says what each lane is doing for the synth and the MIDI output.
 */
class Engine {
public:
    TripleBuffer<Set> lanes; // the model publishes, process() reads

    struct Output {
        // a lane's value per synth target (normalised), or -1 where no lane locks it
        std::array<float, kMaxSynthTargets> synth {};
        struct Cc { int number, value; };
        std::array<Cc, kMaxLanes> cc {};
        int ccCount = 0;
    };

    /**
     * Once per audio block. `step` is the sequencer's step count since it started (the first step
     * is 0; -1 before it starts), `frac` how far into that step (0..1), `rolling` whether Roll is
     * held while playing. Fills `out`; CCs only when their value changed.
     */
    void process (long long step, double frac, bool rolling, Output& out) noexcept {
        if (lanes.update()) adopt();
        auto& set = lanes.read();
        std::fill (out.synth.begin(), out.synth.end(), -1.0f);
        out.ccCount = 0;

        for (int i = 0; i < set.count; ++i) {
            auto& l = set.lanes[(size_t) i];
            auto& r = runtime[(size_t) i];
            const int steps = juce::jlimit (1, kMaxSteps, l.length);
            const double pos = step < 0 ? 0.0 : (double) (step % steps) + juce::jlimit (0.0, 0.999, frac);

            if (rolling && l.linked && l.on && step >= 0) record (set, l, r, pos);
            else r.recording = false;
            recording[(size_t) i].store (r.recording ? l.uid : 0, std::memory_order_relaxed);

            if (! l.on) { r.lastCc = -1; continue; }
            float v = valueAt (l, pos);
            if (r.recording && ! l.snap) {
                // glide towards what the next cell is about to be written to, not its old value
                const int n = l.cellCount();
                const double c = pos * kCellsPerStep;
                const int i0 = ((int) c) % n, i1 = (i0 + 1) % n;
                const float next = l.cells[(size_t) i1] + (r.target[(size_t) i1] - l.cells[(size_t) i1]) * juce::jlimit (0.0f, 1.0f, set.write);
                v = l.cells[(size_t) i0] + (next - l.cells[(size_t) i0]) * (float) (c - std::floor (c));
            }
            if (l.kind == Kind::Synth && l.target >= 0 && l.target < kMaxSynthTargets) {
                if (out.synth[(size_t) l.target] < 0.0f) out.synth[(size_t) l.target] = v; // the upper lane wins
            } else if (l.kind == Kind::Cc) {
                const int cc = juce::jlimit (0, 127, (int) std::lround (v * 127.0f));
                if (cc != r.lastCc) out.cc[(size_t) out.ccCount++] = { juce::jlimit (0, 127, l.target), cc };
                r.lastCc = cc;
            }
        }
    }

    // Message thread: moves the queued recorded cells into `fn(uid, cell, value)`.
    template <typename Fn>
    void takeWrites (Fn&& fn) {
        int r = readIndex.load (std::memory_order_acquire);
        const int w = writeIndex.load (std::memory_order_acquire);
        for (; r != w; ++r) {
            const auto& e = queue[(size_t) (r % kQueue)];
            fn (e.uid, e.cell, e.value);
        }
        readIndex.store (r, std::memory_order_release);
    }

    // How many recorded writes the model has taken so far (a published copy holds these).
    int consumed() const noexcept { return readIndex.load (std::memory_order_acquire); }

    // For the UI: the line a lane is recording towards (its uid, else 0), and a change counter.
    int recordingUid (int index) const noexcept { return recording[(size_t) index].load (std::memory_order_relaxed); }
    float ghost (int index, int cell) const noexcept { return ghosts[(size_t) index][(size_t) cell].load (std::memory_order_relaxed); }
    int ghostCount() const noexcept { return ghostChanges.load (std::memory_order_relaxed); }

    void seed (std::uint32_t s) noexcept { rng.s = s ? s : 1u; }

private:
    struct Runtime {
        int uid = 0;
        bool recording = false;
        int lastCell = 0, written = 0;
        int lastCc = -1;
        std::array<float, kCells> target {};
    };

    // A new copy from the model: keep each lane's recording and CC state where the lane is the same,
    // and put back what was recorded after the copy was made (the model hasn't stored it yet).
    void adopt() noexcept {
        auto& set = lanes.read();
        const int w = writeIndex.load (std::memory_order_acquire);
        if (w - set.applied <= kQueue)
            for (int k = set.applied; k < w; ++k) {
                const auto& e = queue[(size_t) (k % kQueue)];
                for (int i = 0; i < set.count; ++i)
                    if (set.lanes[(size_t) i].uid == e.uid && e.cell >= 0 && e.cell < kCells)
                        set.lanes[(size_t) i].cells[(size_t) e.cell] = e.value;
            }
        std::array<Runtime, kMaxLanes> old;
        std::swap (old, runtime);
        for (int i = 0; i < kMaxLanes; ++i) {
            auto& r = runtime[(size_t) i];
            r = {};
            if (i >= set.count) continue;
            const int uid = set.lanes[(size_t) i].uid;
            for (auto& o : old)
                if (o.uid == uid) { r = o; break; }
            r.uid = uid;
            if (r.recording && r.lastCell >= set.lanes[(size_t) i].cellCount()) r.recording = false;
            if (r.recording) // the lane may have moved up: its ghost goes with it
                for (int c = 0; c < kCells; ++c) ghosts[(size_t) i][(size_t) c].store (r.target[(size_t) c], std::memory_order_relaxed);
        }
    }

    void record (const Set& set, Lane& l, Runtime& r, double pos) noexcept {
        const int n = l.cellCount();
        const int cell = juce::jlimit (0, n - 1, (int) (pos * kCellsPerStep));
        const int index = (int) (&l - set.lanes.data());
        if (! r.recording || r.written >= n) {
            randomLine (l, rng, r.target.data());
            for (int c = 0; c < kCells; ++c)
                ghosts[(size_t) index][(size_t) c].store (c < n ? r.target[(size_t) c] : 0.0f, std::memory_order_relaxed);
            ghostChanges.fetch_add (1, std::memory_order_relaxed);
            if (! r.recording) r.lastCell = (cell + n - 1) % n;
            r.recording = true;
            r.written = 0;
        }
        const int ahead = (cell - r.lastCell + n) % n;
        if (ahead == 0 || ahead > n / 2 + 1) return; // not moved on (or a jump back)
        const float k = juce::jlimit (0.0f, 1.0f, set.write);
        for (int d = 1; d <= ahead; ++d) {
            const int c = (r.lastCell + d) % n;
            float& v = l.cells[(size_t) c];
            v += (r.target[(size_t) c] - v) * k;
            push ({ l.uid, c, v });
        }
        r.written += ahead;
        r.lastCell = cell;
    }

    void push (const Write& e) noexcept {
        const int w = writeIndex.load (std::memory_order_relaxed);
        if (w - readIndex.load (std::memory_order_acquire) >= kQueue) return; // full: the model is behind
        queue[(size_t) (w % kQueue)] = e;
        writeIndex.store (w + 1, std::memory_order_release);
    }

    static constexpr int kQueue = 8192;
    std::array<Write, kQueue> queue {};
    std::atomic<int> writeIndex { 0 }, readIndex { 0 };
    std::array<Runtime, kMaxLanes> runtime {};
    std::array<std::atomic<int>, kMaxLanes> recording {};
    std::array<std::array<std::atomic<float>, kCells>, kMaxLanes> ghosts {};
    std::atomic<int> ghostChanges { 0 };
    Rng rng;
};

} // namespace Locks
