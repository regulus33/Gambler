#include "UiBridge.h"
#include "../PluginProcessor.h"
#include "../util/PlatformUtils.h"

namespace {
    using ID = juce::String;
    namespace P = Params::Keys::ID;

    constexpr int maxUndoDepth = 20;

    // The UI names its MIDI-learnable controls with strings; the registry uses MidiControlId.
    struct LearnTarget {
        const char* uiId;
        MidiControlId control;
    };

    const std::vector<LearnTarget>& learnTargets() {
        static const std::vector<LearnTarget> targets = [] {
            std::vector<LearnTarget> t {
                { "roll", MidiControlId::BUTTON_ROLL },
                { "nudge-left", MidiControlId::BUTTON_NUDGE_LEFT },
                { "nudge-right", MidiControlId::BUTTON_NUDGE_RIGHT },
                { "duplicate", MidiControlId::BUTTON_DUPLICATE },
                { "shuffle", MidiControlId::BUTTON_SHUFFLE },
                { "randomize-step", MidiControlId::BUTTON_RANDOMIZE },
                { "randomize-all", MidiControlId::BUTTON_RANDOMIZE_ALL },
                { "clear-step", MidiControlId::BUTTON_CLEAR },
                { "clear-page", MidiControlId::BUTTON_CLEAR_PAGE },
                { "follow", MidiControlId::RANGE_FOLLOW },
                { "play", MidiControlId::PLAY_PAUSE },
                { "stop", MidiControlId::STOP },
                { "subdivision", MidiControlId::SUBDIVISION_SLIDER },
                { "latch", MidiControlId::SCALE_LATCH },
                { "bake", MidiControlId::DESTRUCTIVE_SCALE },
                { "range", MidiControlId::NOTE_RANGE_MIN },
                { "probability", MidiControlId::PROBABILITY_SLIDER },
                { "preset-prev", MidiControlId::PRESET_CYCLE_DOWN },
                { "preset-next", MidiControlId::PRESET_CYCLE_UP },
                { "scene", MidiControlId::SCENE_SLIDER },
                { "scene-b", MidiControlId::SCENE_CAPTURE },
            };
            return t;
        }();
        return targets;
    }

    // Indexed families: "key-3", "step-0", "cycle-7".
    struct LearnFamily {
        const char* prefix;
        MidiControlId first;
        int count;
    };
    constexpr LearnFamily learnFamilies[] = {
        { "key-", MidiControlId::SCALE_NOTE_C, 12 },
        { "step-", MidiControlId::STEP_0, 8 },
        { "cycle-", MidiControlId::SUBSEQ_BAR_0, 8 },
    };

    MidiControlId controlForUiId (const juce::String& uiId) {
        for (const auto& family : learnFamilies) {
            if (uiId.startsWith (family.prefix)) {
                const int index = uiId.fromFirstOccurrenceOf (family.prefix, false, false).getIntValue();
                if (index >= 0 && index < family.count)
                    return static_cast<MidiControlId> (static_cast<int> (family.first) + index);
            }
        }
        for (const auto& target : learnTargets())
            if (uiId == target.uiId) return target.control;
        return MidiControlId::COUNT;
    }

    juce::String uiIdForControl (MidiControlId control) {
        const int value = static_cast<int> (control);
        for (const auto& family : learnFamilies) {
            const int first = static_cast<int> (family.first);
            if (value >= first && value < first + family.count)
                return juce::String (family.prefix) + juce::String (value - first);
        }
        for (const auto& target : learnTargets())
            if (control == target.control) return target.uiId;
        return {};
    }

    int intOf (const juce::var& payload, const char* key, int fallback = 0) {
        const auto& v = payload[key];
        return v.isVoid() ? fallback : static_cast<int> (v);
    }

    bool boolOf (const juce::var& payload, const char* key) {
        return static_cast<bool> (payload[key]);
    }

    bool validStep (int step) { return step >= 0 && step < ParamConstants::MAX_STEPS; }
    bool validSub (int sub) { return sub >= 0 && sub < ParamConstants::MAX_SUBSTEPS; }
}

UiBridge::UiBridge (PluginProcessor& p) : processor (p) {
    for (auto* param : processor.getParameters())
        if (auto* withId = dynamic_cast<juce::RangedAudioParameter*> (param))
            processor.getAPVTS().addParameterListener (withId->paramID, this);
    processor.getInternalState().addListener (this);

    // These fire on the audio thread (or wherever a parameter was changed): only set flags.
    processor.onSequenceTick = [this] { tickPending = true; };
    processor.onNoteOff = [this] { noteOffPending = true; };
    processor.onMidiLearned = [this] { dirty = true; };
    processor.onPlayPauseTriggered = [this] { dirty = true; };
    processor.onStopTriggered = [this] { dirty = true; };
    processor.onPresetCycleUp = [this] { presetCyclePending = 1; };
    processor.onPresetCycleDown = [this] { presetCyclePending = -1; };
    processor.onChordChanged = [this] { dirty = true; };

    // The shift layer is gone from the UI; make sure a saved "shift on" can't redirect MIDI buttons.
    processor.getState().setIsShift (false);

    startTimerHz (60);
}

UiBridge::~UiBridge() {
    stopTimer();
    processor.onSequenceTick = nullptr;
    processor.onNoteOff = nullptr;
    processor.onMidiLearned = nullptr;
    processor.onPlayPauseTriggered = nullptr;
    processor.onStopTriggered = nullptr;
    processor.onPresetCycleUp = nullptr;
    processor.onPresetCycleDown = nullptr;
    processor.onChordChanged = nullptr;

    processor.getInternalState().removeListener (this);
    for (auto* param : processor.getParameters())
        if (auto* withId = dynamic_cast<juce::RangedAudioParameter*> (param))
            processor.getAPVTS().removeParameterListener (withId->paramID, this);
}

void UiBridge::emit (const juce::Identifier& event, const juce::var& payload) const {
    if (onEvent) onEvent (event, payload);
}

void UiBridge::toast (const juce::String& text) const {
    emit ("toast", text);
}

void UiBridge::reportBug() const {
    // Field ids match .github/ISSUE_TEMPLATE/bug_report.yml, which GitHub pre-fills from the query string
    const auto format = juce::String (juce::AudioProcessor::getWrapperTypeDescription (processor.wrapperType));
    const auto host = processor.wrapperType == juce::AudioProcessor::wrapperType_Standalone
                          ? juce::String ("Standalone app")
                          : format + " in " + juce::PluginHostType().getHostDescription();
    const auto url = juce::URL ("https://github.com/regulus33/Gambler/issues/new")
                         .withParameter ("template", "bug_report.yml")
                         .withParameter ("labels", "bug")
                         .withParameter ("version", JucePlugin_VersionString)
                         .withParameter ("platform", juce::SystemStats::getOperatingSystemName()
                                                         + " (" + juce::SystemStats::getDeviceDescription() + ")")
                         .withParameter ("host", host);

    // App extensions (AUv3) have no access to UIApplication, so opening a URL silently does nothing there
    const bool canOpenUrls = ! (PlatformUtils::isIOS() && processor.wrapperType == juce::AudioProcessor::wrapperType_AudioUnitv3);

    if (canOpenUrls && url.launchInDefaultBrowser())
        return;

    juce::SystemClipboard::copyTextToClipboard (url.toString (true));
    toast ("Bug report link copied. Paste it into Safari to open the form.");
}

void UiBridge::flush() {
    if (const int direction = presetCyclePending.exchange (0); direction != 0)
        cyclePreset (direction);

    auto& state = processor.getState();
    const bool ticked = tickPending.exchange (false);

    // Notes generated by Roll on the audio thread are written to the state here, and so is
    // what the lock lanes record while Roll is held (which marks the state dirty).
    state.applyPendingNoteWrites();
    processor.getLocks().sync();
    if (const int ghosts = processor.getLockEngine().ghostCount(); ghosts != lastGhostCount) {
        lastGhostCount = ghosts; // a lane started recording a new line
        dirty = true;
    }
    bool recording = false;
    for (int i = 0; i < processor.getLocks().count(); ++i)
        recording = recording || processor.getLockEngine().recordingUid (i) != 0;
    if (recording != wasRecording) { wasRecording = recording; dirty = true; }

    // A step on its own is only a `tick`: the full state is a lot to build, send and draw many times a
    // second. It goes out too when a tick can't tell the whole story: steps were skipped or started
    // over, or the callback was only asking for a redraw (MIDI-mapped controls do).
    if (ticked) {
        const long long count = state.tickCount();
        if (count != lastTickCount + 1) dirty = true;
        lastTickCount = count;
    }
    if (const int transport = static_cast<int> (processor.getSequencerState()); transport != lastTransport) {
        lastTransport = transport; // e.g. the host started playing
        dirty = true;
    }

    if (ticked) {
        const int step = state.getCurrentIndex();
        auto* tick = new juce::DynamicObject();
        tick->setProperty ("step", step);
        tick->setProperty ("sub", step >= 0 ? state.step (step).effectiveCurrentSubstep() : 0);
        // what actually sounded: -1 for a rest or when the step's chance missed
        tick->setProperty ("note", step >= 0 ? state.getLastPlayedNote() : -1);
        tick->setProperty ("lockStep", (double) (state.tickCount() - 1)); // where the lock lanes are
        emit ("tick", juce::var (tick));
    }

    if (noteOffPending.exchange (false))
        emit ("noteOff", juce::var());

    if (dirty.exchange (false) && onEvent)
        emit ("state", buildSnapshot());
}

//==============================================================================
juce::var UiBridge::buildSnapshot() const {
    auto& state = processor.getState();
    const auto filter = state.scaleQuantizer().playbackFilter();
    auto* root = new juce::DynamicObject();

    root->setProperty ("length", state.getLength());
    root->setProperty ("selectedStep", state.getSelectedStepForEditing());
    root->setProperty ("currentStep", state.getCurrentIndex());
    root->setProperty ("page", state.getViewWindowStart() / 8);
    root->setProperty ("roll", state.getIsRandom());

    switch (processor.getSequencerState()) {
        case PluginProcessor::PlaybackState::Playing: root->setProperty ("transport", "playing"); break;
        case PluginProcessor::PlaybackState::Paused:  root->setProperty ("transport", "paused"); break;
        case PluginProcessor::PlaybackState::Stopped: root->setProperty ("transport", "stopped"); break;
    }

    // Notes as they're edited: scene B's while capturing it, else as heard (B's where the slider
    // is at B and B has them). nb marks the notes B changes. Chance is A's, plus B's where it differs.
    juce::Array<juce::var> steps;
    for (int i = 0; i < ParamConstants::MAX_STEPS; ++i) {
        const Step s = state.editStep (i);
        auto* step = new juce::DynamicObject();
        step->setProperty ("count", s.substepCount());
        step->setProperty ("cur", s.currentSubstep());
        step->setProperty ("sel", juce::jlimit (0, s.substepCount() - 1, s.selectedSubstep()));
        step->setProperty ("chance", state.getStepChance (i));
        if (s.chanceInB()) step->setProperty ("chanceB", state.sceneStep (i, Step::View::B).chance());
        juce::Array<juce::var> notes, inB;
        bool anyB = false;
        for (int n = 0; n < ParamConstants::MAX_SUBSTEPS; ++n) {
            notes.add (filter.quantize (s.note (n)));
            const bool b = n < s.substepCount() && s.noteInB (n);
            inB.add (b);
            anyB = anyB || b;
        }
        step->setProperty ("notes", notes);
        if (anyB) step->setProperty ("nb", inB);
        steps.add (juce::var (step));
    }
    root->setProperty ("steps", steps);

    auto* scene = new juce::DynamicObject();
    const int synthChanges = processor.getSynthScene() != nullptr ? processor.getSynthScene()->changes() : 0;
    scene->setProperty ("pos", state.getScenePos());
    scene->setProperty ("editing", state.isEditingSceneB() ? "B" : "A");
    scene->setProperty ("changes", state.sceneBChanges() + synthChanges);
    scene->setProperty ("synthChanges", synthChanges);
    root->setProperty ("scene", juce::var (scene));

    root->setProperty ("locks", processor.getLocks().toVar());
    root->setProperty ("lockStep", (double) (state.tickCount() - 1));

    juce::Array<juce::var> scale;
    for (int pc = 0; pc < 12; ++pc) scale.add (state.getGlobalScaleNote (pc));
    root->setProperty ("scale", scale);

    juce::Array<juce::var> ranges;
    for (int i = 0; i < state.getNoteRangeCount(); ++i) {
        const auto r = state.getNoteRange (i);
        auto* range = new juce::DynamicObject();
        range->setProperty ("min", r.min);
        range->setProperty ("max", r.max);
        ranges.add (juce::var (range));
    }
    root->setProperty ("ranges", ranges);

    // Range follow: the chord in use (empty when off or nothing is held) and the
    // notes a gesture or Roll can land on right now, which the melody grid uses as rows.
    const auto& quantizer = state.scaleQuantizer();
    root->setProperty ("rangeFollow", static_cast<int> (quantizer.followMode()));
    juce::Array<juce::var> chord, allowed;
    const auto chordNotes = quantizer.followChord();
    const auto editable = quantizer.editFilter().allowed;
    for (int n = 0; n <= 127; ++n) {
        if (chordNotes.test (static_cast<size_t> (n))) chord.add (n);
        if (editable.test (static_cast<size_t> (n))) allowed.add (n);
    }
    root->setProperty ("chord", chord);
    root->setProperty ("allowed", allowed);

    root->setProperty ("probPercent", state.getRollPercent());
    if (state.hasRollPercentB()) root->setProperty ("probPercentB", state.getRollPercentB());

    juce::Array<juce::var> colours;
    for (int pc = 0; pc < 12; ++pc)
        colours.add ("#" + state.getNoteColour (pc).toDisplayString (false).toLowerCase());
    root->setProperty ("colours", colours);

    root->setProperty ("bpm", juce::roundToInt (state.getClockBpm()));
    root->setProperty ("subdivision", state.getClockSubdivision());
    root->setProperty ("clockMode", state.getClockMode());
    root->setProperty ("channel", state.getMidiOutputChannel());
    root->setProperty ("noteLength", state.getNoteLength());
    root->setProperty ("previewNotes", state.getPreviewNotesOnEdit());
    root->setProperty ("followStep", state.getFollowStep());
    root->setProperty ("restartOnPlay", state.getRestartOnPlay());
    root->setProperty ("latch", processor.getAPVTS().getRawParameterValue (P::SCALE_LATCH)->load() > 0.5f);
    root->setProperty ("bake", state.getBake());

    const auto& presets = processor.getPresetManager();
    juce::Array<juce::var> presetNames;
    for (const auto& name : presets.getPresetNames()) presetNames.add (name);
    root->setProperty ("presets", presetNames);
    root->setProperty ("presetName", presets.getCurrentPresetName());

    const auto& registry = processor.getMidiLearnRegistry();
    auto* learn = new juce::DynamicObject();
    auto* mappings = new juce::DynamicObject();
    for (int c = 0; c < static_cast<int> (MidiControlId::COUNT); ++c) {
        const auto control = static_cast<MidiControlId> (c);
        if (const auto midi = registry.getMidiForControl (control)) {
            const auto uiId = uiIdForControl (control);
            if (uiId.isNotEmpty()) mappings->setProperty (uiId, midi->toString());
        }
    }
    learn->setProperty ("active", registry.isLearning());
    const auto learning = uiIdForControl (registry.getLearningControl());
    learn->setProperty ("selected", learning.isEmpty() ? juce::var() : juce::var (learning));
    learn->setProperty ("mappings", juce::var (mappings));
    root->setProperty ("learn", juce::var (learn));

    root->setProperty ("canUndo", canUndo());
    root->setProperty ("synth", synthState());
    return juce::var (root);
}

juce::var UiBridge::synthState() const {
    if (!processor.hasSynth()) return {};
    auto& apvts = processor.getAPVTS();
    auto* synth = new juce::DynamicObject();
    synth->setProperty ("on", apvts.getRawParameterValue (SynthParams::ID::ON)->load() > 0.5f);

    // The knobs show the scene being edited (picked with the A/B buttons, apart from the slider). A
    // setting B changes also carries both scenes' positions (a, b) for the UI's marks.
    const auto* scene = processor.getSynthScene();
    const bool editingB = scene != nullptr && processor.isEditingSceneB();

    juce::Array<juce::var> params;
    const auto& layout = SynthParams::uiLayout();
    for (size_t i = 0; i < layout.size(); ++i) {
        const auto& entry = layout[i];
        auto* param = dynamic_cast<juce::RangedAudioParameter*> (apvts.getParameter (entry.id));
        if (param == nullptr) continue;
        const float aValue = apvts.getRawParameterValue (entry.id)->load();
        const float aNorm = param->getValue();
        const bool inB = scene != nullptr && scene->has (i);
        const float bValue = inB ? scene->get (i) : aValue;
        const float bNorm = inB ? param->convertTo0to1 (bValue) : aNorm;
        const float value = editingB ? bValue : aValue;

        auto* p = new juce::DynamicObject();
        p->setProperty ("id", entry.id);
        p->setProperty ("group", entry.group);
        p->setProperty ("label", entry.label);
        p->setProperty ("norm", editingB ? bNorm : aNorm);
        p->setProperty ("def", param->getDefaultValue());
        if (inB) {
            p->setProperty ("a", aNorm);
            p->setProperty ("b", bNorm);
        }
        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (param)) {
            juce::Array<juce::var> choices;
            for (const auto& c : choice->choices) choices.add (c);
            const int index = juce::jlimit (0, choice->choices.size() - 1, (int) std::lround (value));
            p->setProperty ("choices", choices);
            p->setProperty ("value", index);
            p->setProperty ("text", choice->choices[index]);
        } else {
            p->setProperty ("value", value);
            p->setProperty ("text", SynthParams::formatValue (entry.unit, value));
        }
        params.add (juce::var (p));
    }
    synth->setProperty ("params", params);


    juce::Array<juce::var> patches;
    juce::String patch;
    if (const auto* manager = processor.getSynthPatches()) {
        for (const auto& name : manager->getPresetNames()) patches.add (name);
        patch = manager->getCurrentPresetName();
    }
    synth->setProperty ("patches", patches);
    synth->setProperty ("patch", patch);

    // what the mod matrix can move: a row's target value n is modTargets[n - 1]
    juce::Array<juce::var> targets;
    for (const auto& t : SynthParams::modTargets()) {
        auto* o = new juce::DynamicObject();
        o->setProperty ("id", t.id);
        o->setProperty ("label", t.label);
        targets.add (juce::var (o));
    }
    synth->setProperty ("modTargets", targets);
    return juce::var (synth);
}

void UiBridge::loadSynthPatch (const juce::String& name) {
    auto* patches = processor.getSynthPatches();
    if (patches == nullptr) return;
    if (auto xml = patches->loadPreset (name)) {
        processor.applySynthPatch (*xml);
        patches->setCurrentPresetName (name);
        dirty = true;
    }
}

void UiBridge::setSynthParam (const juce::var& payload) {
    if (!processor.hasSynth()) return;
    const auto id = payload["id"].toString();
    const int layoutIndex = SynthScene::indexOf (id);
    const bool known = id == SynthParams::ID::ON || layoutIndex >= 0;
    auto* param = known ? dynamic_cast<juce::RangedAudioParameter*> (processor.getAPVTS().getParameter (id)) : nullptr;
    if (param == nullptr) return;

    // `norm` (0..1, for sliders) or `value` (real units: a choice index, octave, on/off)
    const float norm = juce::jlimit (0.0f, 1.0f, payload.hasProperty ("norm")
                           ? static_cast<float> (static_cast<double> (payload["norm"]))
                           : param->convertTo0to1 (static_cast<float> (static_cast<double> (payload["value"]))));

    // While editing B, a synth setting changes scene B only (back to "same as A" when it ends up
    // where A is).
    auto* scene = processor.getSynthScene();
    if (scene != nullptr && processor.isEditingSceneB() && layoutIndex >= 0) {
        const float value = param->convertFrom0to1 (norm);
        const float aValue = processor.getAPVTS().getRawParameterValue (id)->load();
        if (std::abs (value - aValue) <= 1.0e-6f * juce::jmax (1.0f, std::abs (aValue))) scene->reset ((size_t) layoutIndex);
        else scene->set ((size_t) layoutIndex, value);
        dirty = true;
        return;
    }
    param->setValueNotifyingHost (norm);
}

//==============================================================================
void UiBridge::handleAction (const juce::String& action, const juce::var& payload) {
    auto& state = processor.getState();
    const int step = intOf (payload, "step", -1);
    const int sub = intOf (payload, "sub", -1);
    dirty = true;

    if (action == "ready") {
        // nothing to do: the dirty flag above makes the next flush push a full state
    }
    // ---- selection and note editing
    else if (action == "selectStep" && validStep (step)) {
        state.setSelectedStepForEditing (step);
        if (boolOf (payload, "audition")) previewSelected();
    }
    else if (action == "selectSub" && validStep (step) && validSub (sub)) {
        state.setSelectedSubstepIndex (step, juce::jmin (sub, state.getStepNotesLength (step) - 1));
        if (boolOf (payload, "audition")) previewSelected();
    }
    else if (action == "jumpTo" && validStep (step)) {
        if (step < state.getLength()) state.setCurrentIndex (step);
    }
    else if (action == "shiftNote" && validStep (step) && validSub (sub)) {
        const int note = state.shiftStepNote (step, sub, intOf (payload, "delta"));
        if (note >= 0 && step == state.getSelectedStepForEditing()) previewSelected (note);
    }
    else if (action == "setNote" && validStep (step) && sub >= 0 && sub < state.getStepNotesLength (step)) {
        // One drawn stroke sends many of these; only the first asks for an undo point.
        if (boolOf (payload, "undo")) pushUndo();
        const int note = intOf (payload, "note", -1);
        state.setEditStepNote (step, sub, state.storedNoteFor (note < 0 ? -1 : juce::jlimit (0, 127, note)));
        if (note >= 0) previewSelected (state.getQuantizedEditStepNote (step, sub));
    }
    else if (action == "addSub" && validStep (step)) {
        pushUndo();
        if (state.addSubstep (step)) previewSelected();
    }
    else if (action == "removeSub" && validStep (step)) {
        pushUndo();
        state.removeSubstep (step, sub);
    }
    // ---- sequence
    else if (action == "setLength") {
        state.setLength (juce::jlimit (1, ParamConstants::MAX_STEPS, intOf (payload, "length", state.getLength())));
    }
    else if (action == "setPage") {
        state.setViewWindowStart (juce::jlimit (0, 7, intOf (payload, "page")) * 8);
    }
    else if (action == "roll") {
        setFloatParam (P::ROLL, boolOf (payload, "on") ? 1.0f : 0.0f);
    }
    else if (action == "nudge") {
        pushUndo();
        if (intOf (payload, "dir") < 0) state.nudgeLeft(); else state.nudgeRight();
    }
    else if (action == "duplicate") {
        pushUndo();
        pulseParam (P::DUPLICATE);
    }
    else if (action == "shuffle") {
        pushUndo();
        pulseParam (P::SHUFFLE);
    }
    else if (action == "randomize") {
        pushUndo();
        const bool all = payload["scope"].toString() == "all";
        pulseParam (all ? P::RANDOMIZE_ALL : P::RANDOMIZE_STEP);
        if (! all) previewSelected();
    }
    else if (action == "clear") {
        pushUndo();
        const auto scope = payload["scope"].toString();
        if (scope == "all") clearAll();
        else if (scope == "steps") { // a run of steps: the phone shows 16 a page
            const int from = juce::jlimit (0, ParamConstants::MAX_STEPS, intOf (payload, "from"));
            const int to = juce::jmin (ParamConstants::MAX_STEPS, from + juce::jlimit (0, ParamConstants::MAX_STEPS, intOf (payload, "count")));
            for (int i = from; i < to; ++i) {
                for (int n = 0; n < ParamConstants::MAX_SUBSTEPS; ++n)
                    state.setEditStepNote (i, n, -1); // in scene B while capturing it
                state.setEditStepChance (i, 100);
            }
        }
        else pulseParam (scope == "page" ? P::CLEAR_WINDOW : P::CLEAR_STEP);
    }
    else if (action == "undo") {
        undo();
    }
    // ---- scale, ranges, chance
    else if (action == "setScaleNote") {
        state.setGlobalScaleNote (intOf (payload, "pc"), boolOf (payload, "on"));
    }
    else if (action == "setRange") {
        state.setNoteRange (intOf (payload, "index"), intOf (payload, "min"), intOf (payload, "max", 127));
    }
    else if (action == "addRange") {
        state.addNoteRange();
    }
    else if (action == "removeRange") {
        state.removeNoteRange (intOf (payload, "index"));
    }
    else if (action == "setProbPercent") {
        state.setEditRollPercent (intOf (payload, "percent", 100));
    }
    else if (action == "setChance" && validStep (step)) {
        // One drag sends many of these; only the first asks for an undo point.
        if (boolOf (payload, "undo")) pushUndo();
        state.setEditStepChance (step, intOf (payload, "chance", 100));
    }
    // ---- transport and settings
    else if (action == "playPause") {
        processor.togglePlayPause();
    }
    else if (action == "stop") {
        processor.stopSequencer();
    }
    else if (action == "setParam") {
        setParam (payload["id"].toString(), payload["value"]);
    }
    else if (action == "setSynthParam") {
        setSynthParam (payload);
    }
    else if (action == "saveSynthPatch") {
        const auto name = payload["name"].toString().trim();
        auto* patches = processor.getSynthPatches();
        if (patches != nullptr && name.isNotEmpty() && patches->savePreset (name, *processor.getSynthPatchXml())) {
            patches->setCurrentPresetName (name);
            toast ("Saved patch \"" + name + "\"");
            dirty = true;
        } else if (patches != nullptr) {
            toast ("Could not save that patch");
        }
    }
    // ---- the lock lanes
    else if (action == "addLockLane") {
        if (processor.getLocks().add (payload["target"].toString()) == 0) toast ("Eight lanes is the most");
    }
    else if (action == "removeLockLane") {
        processor.getLocks().remove ((int) payload["uid"]);
    }
    else if (action == "setLockLane") {
        const int uid = (int) payload["uid"];
        if (auto* o = payload.getDynamicObject())
            for (const auto& p : o->getProperties())
                if (p.name.toString() != "uid") processor.getLocks().set (uid, p.name.toString(), p.value);
    }
    else if (action == "drawLock") {
        if (auto* values = payload["values"].getArray())
            processor.getLocks().draw ((int) payload["uid"], (int) payload["from"], *values);
    }
    else if (action == "rollLockLane") {
        processor.getLocks().roll ((int) payload["uid"]);
    }
    else if (action == "setLockWrite") {
        processor.getLocks().setWrite ((float) (double) payload["amount"]);
    }
    // ---- the A/B scene slider
    else if (action == "setScenePos") {
        setFloatParam (P::SCENE_POS, juce::jlimit (0.0f, 1.0f, static_cast<float> (static_cast<double> (payload["pos"]))));
    }
    else if (action == "editScene") {
        processor.setEditingSceneB (payload["scene"].toString() == "B");
    }
    else if (action == "clearSceneB") {
        pushUndo();
        state.clearSceneB();
        if (auto* scene = processor.getSynthScene()) scene->clear();
    }
    else if (action == "clearSynthSceneValue") {
        const int index = SynthScene::indexOf (payload["id"].toString());
        if (auto* scene = processor.getSynthScene(); scene != nullptr && index >= 0) scene->reset ((size_t) index);
    }
    else if (action == "clearSynthSceneB") {
        if (auto* scene = processor.getSynthScene()) {
            scene->clear();
            dirty = true;
        }
    }
    else if (action == "loadSynthPatch") {
        loadSynthPatch (payload["name"].toString());
    }
    else if (action == "deleteSynthPatch") {
        const auto name = payload["name"].toString();
        if (auto* patches = processor.getSynthPatches(); patches != nullptr && patches->deletePreset (name)) {
            if (patches->getCurrentPresetName() == name) patches->setCurrentPresetName ({});
            dirty = true;
        }
    }
    else if (action == "cycleSynthPatch") {
        if (auto* patches = processor.getSynthPatches()) {
            const auto names = patches->getPresetNames();
            if (! names.isEmpty()) {
                const int current = patches->getPresetIndex (patches->getCurrentPresetName());
                const int dir = intOf (payload, "dir", 1) < 0 ? -1 : 1;
                const int next = current < 0 ? (dir > 0 ? 0 : names.size() - 1) : (current + dir + names.size()) % names.size();
                loadSynthPatch (names[next]);
            }
        }
    }
    else if (action == "setColour") {
        const auto hex = payload["colour"].toString().trimCharactersAtStart ("#");
        if (hex.length() == 6)
            state.setNoteColour (intOf (payload, "pc"), juce::Colour::fromString ("ff" + hex));
    }
    else if (action == "resetColours") {
        processor.getInternalState().resetNoteColours();
    }
    // ---- presets
    else if (action == "savePreset") {
        const auto name = payload["name"].toString().trim();
        auto& presets = processor.getPresetManager();
        if (auto xml = processor.getStateAsXml(); name.isNotEmpty() && xml && presets.savePreset (name, *xml)) {
            presets.setCurrentPresetName (name);
            presets.refreshPresetList();
            toast ("Saved \"" + name + "\"");
        } else {
            toast ("Could not save that preset");
        }
    }
    else if (action == "loadPreset") {
        loadPreset (payload["name"].toString());
    }
    else if (action == "deletePreset") {
        const auto name = payload["name"].toString();
        auto& presets = processor.getPresetManager();
        if (presets.deletePreset (name)) {
            presets.refreshPresetList();
            if (presets.getCurrentPresetName() == name) presets.setCurrentPresetName ({});
        }
    }
    else if (action == "cyclePreset") {
        cyclePreset (intOf (payload, "dir", 1));
    }
    // ---- MIDI learn
    else if (action == "learnToggle") {
        auto& registry = processor.getMidiLearnRegistry();
        if (registry.isLearning()) registry.exitLearnMode(); else registry.enterLearnMode();
    }
    else if (action == "learnSelect") {
        const auto control = controlForUiId (payload["id"].toString());
        if (control != MidiControlId::COUNT) processor.getMidiLearnRegistry().setLearningControl (control);
    }
    else if (action == "learnClear") {
        const auto control = controlForUiId (payload["id"].toString());
        if (control != MidiControlId::COUNT) processor.getMidiLearnRegistry().clearMapping (control);
    }
    else if (action == "exportMidi") {
        if (onExportRequested) onExportRequested();
    }
    else if (action == "reportBug") {
        reportBug();
    }
    else {
        DBG ("UiBridge: ignored action '" << action << "'");
    }
}

void UiBridge::setParam (const juce::String& id, const juce::var& value) {
    const auto number = static_cast<float> (static_cast<double> (value));
    const auto flag = static_cast<bool> (value) ? 1.0f : 0.0f;

    if (id == "bpm")               setFloatParam (P::CLOCK_BPM, number);
    else if (id == "subdivision")  setFloatParam (P::CLOCK_SUBDIVISION, number);
    else if (id == "clockMode")    setFloatParam (P::CLOCK_MODE, number);
    else if (id == "channel")      setFloatParam (P::MIDI_OUTPUT_CHANNEL, number);
    else if (id == "noteLength")   setFloatParam (P::PREF_NOTE_LENGTH, number);
    else if (id == "previewNotes") setFloatParam (P::PREF_PREVIEW_NOTES, flag);
    else if (id == "followStep")   setFloatParam (P::PREF_FOLLOW_STEP, flag);
    else if (id == "restartOnPlay") setFloatParam (P::PREF_RESTART_ON_PLAY, flag);
    else if (id == "latch")      { setFloatParam (P::SCALE_LATCH, flag); if (! flag) processor.latchTurnedOff(); }
    else if (id == "bake") {
        // Turning Bake on commits every stored note; keep an undo point for that
        if (flag > 0.5f && ! processor.getState().getBake()) pushUndo();
        setFloatParam (P::PREF_BAKE, flag);
    }
    else if (id == "rangeFollow")  setFloatParam (P::RANGE_FOLLOW, number);
}

/** Set a parameter from its real-world value (clamped to the parameter's range). */
void UiBridge::setFloatParam (const juce::String& paramId, float value) {
    if (auto* param = processor.getAPVTS().getParameter (paramId))
        param->setValueNotifyingHost (param->convertTo0to1 (param->getNormalisableRange().snapToLegalValue (value)));
}

/** Trigger parameters act on their rising edge; press and release in one go. */
void UiBridge::pulseParam (const juce::String& paramId) {
    setFloatParam (paramId, 1.0f);
    setFloatParam (paramId, 0.0f);
}

void UiBridge::previewSelected (int noteOverride) {
    if (processor.getState().getPreviewNotesOnEdit())
        processor.triggerCurrentStepMidi (noteOverride);
}

void UiBridge::clearAll() {
    auto& state = processor.getState();
    const bool b = state.isEditingSceneB(); // capturing B: B's notes become rests; the cycle length is shared
    for (int i = 0; i < state.getLength(); ++i) {
        for (int n = 0; n < ParamConstants::MAX_SUBSTEPS; ++n) state.setEditStepNote (i, n, -1);
        if (! b) {
            state.setStepNotesLength (i, 1);
            state.setSelectedSubstepIndex (i, 0);
        }
        state.setEditStepChance (i, 100);
    }
}

void UiBridge::loadPreset (const juce::String& name) {
    auto& presets = processor.getPresetManager();
    if (auto xml = presets.loadPreset (name)) {
        processor.loadStateFromXml (*xml);
        presets.setCurrentPresetName (name);
        processor.getState().setIsShift (false);
        undoStack.clear();
        dirty = true;
    }
}

void UiBridge::cyclePreset (int direction) {
    auto& presets = processor.getPresetManager();
    const auto names = presets.getPresetNames();
    if (names.isEmpty()) return;
    const int current = presets.getPresetIndex (presets.getCurrentPresetName());
    const int next = current < 0 ? 0 : (current + (direction < 0 ? -1 : 1) + names.size()) % names.size();
    loadPreset (names[next]);
}

//==============================================================================
void UiBridge::pushUndo() {
    auto& state = processor.getState();
    UndoEntry entry;
    entry.length = state.getLength();
    for (int i = 0; i < ParamConstants::MAX_STEPS; ++i)
        entry.steps[static_cast<size_t> (i)] = state.step (i).save(); // both scenes
    if (undoStack.size() >= maxUndoDepth) undoStack.erase (undoStack.begin());
    undoStack.push_back (entry);
}

void UiBridge::undo() {
    if (undoStack.empty()) return;
    auto& state = processor.getState();
    const auto& entry = undoStack.back();
    for (int i = 0; i < ParamConstants::MAX_STEPS; ++i) {
        const auto& step = entry.steps[static_cast<size_t> (i)];
        state.step (i).load (step);
        state.setSelectedSubstepIndex (i, juce::jlimit (0, step.count - 1, state.getSelectedSubstepIndex (i)));
    }
    state.setLength (entry.length);
    undoStack.pop_back();
}
