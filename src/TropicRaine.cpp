#include "plugin.hpp"
#include <osdialog.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

static inline float clampf(float x, float a, float b) { return x < a ? a : (x > b ? b : x); }
static inline float sanitizef(float x) { return std::isfinite(x) ? x : 0.f; }

static const char* NOTE_NAMES[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

static std::string midiNoteName(int midi) {
	int n = ((midi % 12) + 12) % 12;
	int oct = (midi / 12) - 1; // MIDI 60 = C4
	return std::string(NOTE_NAMES[n]) + std::to_string(oct);
}

struct ScaleDef {
	const char* name;
	std::vector<int> intervals; // semitones from root
};

static const std::vector<ScaleDef>& getScales() {
	static const std::vector<ScaleDef> scales = {
		{"Chromatic", {0,1,2,3,4,5,6,7,8,9,10,11}},
		{"Major", {0,2,4,5,7,9,11}},
		{"Natural minor", {0,2,3,5,7,8,10}},
		{"Harmonic minor", {0,2,3,5,7,8,11}},
		{"Major pentatonic", {0,2,4,7,9}},
		{"Minor pentatonic", {0,3,5,7,10}},
		{"Dorian", {0,2,3,5,7,9,10}},
		{"Mixolydian", {0,2,3,5,7,9,10}},
		{"Phrygian dominant", {0,1,4,5,7,8,10}},
		{"Whole tone", {0,2,4,6,8,10}}
	};
	return scales;
}


struct NoteNameParamQuantity : ParamQuantity {
	std::string getDisplayValueString() override {
		float v = sanitizef(getValue());
		int midi = (int)std::round(v);
		return midiNoteName(clamp(midi, 24, 127));
	}
	// Parses display strings such as "C4" or "F#3" for typed exact entry.
	void setDisplayValueString(std::string s) override {
		while (!s.empty() && std::isspace((unsigned char) s.front()))
			s.erase(s.begin());
		while (!s.empty() && std::isspace((unsigned char) s.back()))
			s.pop_back();
		if (s.empty())
			return;
		static const char letters[] = "CDEFGAB";
		static const int bases[7] = {0, 2, 4, 5, 7, 9, 11};
		char letter = (char) std::toupper((unsigned char) s[0]);
		int letterIndex = -1;
		for (int i = 0; i < 7; i++) {
			if (letters[i] == letter)
				letterIndex = i;
		}
		if (letterIndex < 0)
			return;
		size_t pos = 1;
		int accidental = 0;
		if (pos < s.size() && (s[pos] == '#' || s[pos] == 'b' || s[pos] == 'B')) {
			accidental = (s[pos] == '#') ? 1 : -1;
			pos++;
		}
		bool negativeOctave = false;
		if (pos < s.size() && s[pos] == '-') {
			negativeOctave = true;
			pos++;
		}
		if (pos >= s.size())
			return;
		int octave = 0;
		for (; pos < s.size(); pos++) {
			if (!std::isdigit((unsigned char) s[pos]))
				return;
			octave = octave * 10 + (s[pos] - '0');
			if (octave > 20)
				return;
		}
		if (negativeOctave)
			octave = -octave;
		int midi = (octave + 1) * 12 + bases[letterIndex] + accidental;
		setValue((float) clamp(midi, 24, 84));
	}
};
static int quantizeToScale(int midi, int root, int scaleIndex, int lowMidi, int highMidi) {
	const auto& scales = getScales();
	scaleIndex = clamp(scaleIndex, 0, (int)scales.size() - 1);
	const auto& intervals = scales[scaleIndex].intervals;
	if (intervals.empty()) return clamp(midi, lowMidi, highMidi);

	// Search nearby for closest scale tone.
	int best = clamp(midi, lowMidi, highMidi);
	int bestDist = 10000;
	for (int oct = -2; oct <= 10; oct++) {
		for (int iv : intervals) {
			int cand = oct * 12 + root + iv;
			if (cand < lowMidi || cand > highMidi) continue;
			int dist = std::abs(cand - midi);
			if (dist < bestDist || (dist == bestDist && cand > best)) {
				bestDist = dist;
				best = cand;
			}
		}
	}
	return clamp(best, lowMidi, highMidi);
}

enum TrigCondition : int {
	COND_ALWAYS = 0,
	COND_1_2,
	COND_2_2,
	COND_1_4,
	COND_2_4,
	COND_3_4,
	COND_4_4,
	COND_FILL,
	COND_NOT_FILL,
	COND_PRE,
	COND_NOT_PRE,
	COND_1ST,
	COND_NOT_1ST,
	COND_COUNT
};

static const char* trigConditionName(int c) {
	switch (clamp(c, 0, COND_COUNT - 1)) {
		case COND_ALWAYS: return "Always";
		case COND_1_2: return "1:2";
		case COND_2_2: return "2:2";
		case COND_1_4: return "1:4";
		case COND_2_4: return "2:4";
		case COND_3_4: return "3:4";
		case COND_4_4: return "4:4";
		case COND_FILL: return "Fill";
		case COND_NOT_FILL: return "Not Fill";
		case COND_PRE: return "Pre";
		case COND_NOT_PRE: return "Not Pre";
		case COND_1ST: return "1st";
		case COND_NOT_1ST: return "Not 1st";
		default: return "Always";
	}
}

struct TropicRaine : Module {
	static constexpr int MAX_STEPS = 64;
	static constexpr int BANKS = 4; // 0-2 presets, 3 custom

	enum ParamId {
		CLOCK_SOURCE_PARAM,
		BPM_PARAM,
		RUN_PARAM,
		RUN_SOURCE_PARAM,
		PATTERN_BANK_PARAM,
		PATTERN_PARAM,
		LENGTH_PARAM,
		SCALE_PARAM,
		ROOT_PARAM,
		TRANSPOSE_SEMITONES_PARAM,
		TRANSPOSE_OCTAVES_PARAM,
		OCTAVE_LOW_PARAM,
		OCTAVE_HIGH_PARAM,
		VARIATION_MODE_PARAM,
		VARIATION_AMOUNT_PARAM,
		SWING_PARAM,
		EDIT_STEP_PARAM,
		EDIT_NOTE_PARAM,
		EDIT_GATE_PARAM,
		EDIT_TIE_PARAM,
		EDIT_PROBABILITY_PARAM,
		EDIT_BAR_PARAM,
		EDIT_STEP_GHOST_PARAM,
		ENUMS(STEP_GATE_BUTTON_PARAM, 16),
		PATTERN_LOCK_PARAM,
		PATTERN_SHIFT_PARAM,
		PATTERN_SHIFT_BARS_PARAM,
		EDIT_RATCHET_PARAM,
		EDIT_CONDITION_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		CLOCK_INPUT,
		RUN_INPUT,
		RESET_INPUT,
		PATTERN_BANK_CV_INPUT,
		PATTERN_CV_INPUT,
		TRANSPOSE_SEMITONES_CV_INPUT,
		TRANSPOSE_OCTAVES_CV_INPUT,
		PROBABILITY_CV_INPUT,
		RATCHET_CV_INPUT,
		VARIATION_AMOUNT_CV_INPUT,
		LENGTH_CV_INPUT,
		SWING_CV_INPUT,
		RANDOMIZE_TRIGGER_INPUT,
		PATTERN_ADVANCE_TRIGGER_INPUT,
		FILL_CV_INPUT,
		INPUTS_LEN
	};
	enum OutputId {
		PITCH_OUTPUT,
		GATE_OUTPUT,
		CLOCK_OUTPUT,
		RESET_OUTPUT,
		END_OF_PATTERN_OUTPUT,
		OUTPUTS_LEN
	};
	enum LightId {
		LIGHTS_LEN
	};

	struct StepData {
		int note = 60;      // MIDI note
		bool gate = false;
		bool tie = false;
		float probability = 1.f;
		bool ghost = false;
		int ratchet = 1;    // 1..4 repeats when the step fires
		int condition = COND_ALWAYS;
	};
	struct PatternData {
		std::string name;
		std::array<StepData, MAX_STEPS> step{};
	};

	std::array<std::vector<PatternData>, BANKS> banks;

	// Spoken pattern name while the underlying param stays the 0-15 index.
	struct PatternNameQuantity : ParamQuantity {
		std::string getDisplayValueString() override {
			auto* m = dynamic_cast<TropicRaine*>(module);
			float v = getValue();
			int idx = std::isfinite(v) ? (int) std::round(v) : 0;
			if (!m)
				return string::f("Pattern %d", idx + 1);
			int bank = m->rawBankIndex();
			int p = m->rawPatternIndex(bank);
			if (bank >= 0 && bank < BANKS && p >= 0 && p < (int) m->banks[bank].size())
				return m->banks[bank][p].name;
			return string::f("Pattern %d", p + 1);
		}
	};

	PatternData customPattern;
	std::string customSourceName = "Fresh custom pattern";
	PatternData undoPatternSnapshot;
	std::string undoSourceName = "Fresh custom pattern";
	bool hasUndoPatternSnapshot = false;
	PatternData barClipboard;
	bool hasBarClipboard = false;
	StepData stepClipboard;
	bool hasStepClipboard = false;

	dsp::SchmittTrigger clockTrigger;
	dsp::SchmittTrigger runButtonTrigger;
	dsp::SchmittTrigger resetTrigger;
	dsp::SchmittTrigger randomizeTrigger;
	dsp::SchmittTrigger patternAdvanceTrigger;
	dsp::PulseGenerator clockOutPulse;
	dsp::PulseGenerator resetOutPulse;
	dsp::PulseGenerator eopOutPulse;
	dsp::PulseGenerator retriggerPulse;

	bool running = true;
	int currentStep = 0;
	float phase = 0.f;
	uint32_t rng = 0x87654321u;
	bool gateHeld = false;
	bool tieActive = false;
	int lastHeldMidi = 60;

	// Pattern Shift / Pattern Lock state
	int shiftBarCounter = 0;
	int patternAdvanceOffset = 0;
	int lockedBank = 0;
	int lockedPattern = 0;
	bool lockedValid = false;
	bool prevPatternLock = false;
	bool prevShiftOn = false;
	int prevShiftBars = 4;
	int heldLength = 16;
	float heldSwing = 0.f;

	// Ratchet scheduler (tempo-relative pulses within a fired step)
	bool ratchetActive = false;
	int ratchetPulsesLeft = 0;
	float ratchetCountdown = 0.f;
	float ratchetGateRemaining = 0.f;
	float ratchetPulseInterval = 0.f;
	float ratchetPulseGate = 0.f;
	float timeSinceLastAdvance = 0.f;

	int lastEditStep = -1;
	int lastEditNote = -999;
	int lastEditGate = -1;
	int lastEditTie = -1;
	float lastEditProb = -1.f;
	int lastEditGhost = -1;
	int lastEditRatchet = -1;
	int lastEditCondition = -1;
	int loopCount = 0;
	bool lastStepPlayed[MAX_STEPS] = {};
	int lastEditBar = -1;
	std::array<int, 16> lastStepGateButtons{};
	bool suppressStepButtonApply = false;
	int lastBank = -1;
	int lastPattern = -1;


	// Spoken step position (Dec 2026): the stored value stays the global
	// step 1-64; the display speaks the step within its bar plus the bar
	// number, e.g. global 34 speaks as "2, Bar 3" ("Step 2 Bar 3" typed
	// entry is parsed back to the global value, as is a plain number).
	struct StepBarQuantity : ParamQuantity {
		std::string getDisplayValueString() override {
			int g = (int) std::round(getValue());
			g = g < 1 ? 1 : (g > 64 ? 64 : g);
			return string::f("%d, Bar %d", (g - 1) % 16 + 1, (g - 1) / 16 + 1);
		}
		void setDisplayValueString(std::string s) override {
			std::string low = s;
			for (char& c : low) if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
			int nums[4]; int poss[4]; int n = 0;
			for (size_t i = 0; i < low.size() && n < 4;) {
				if (low[i] >= '0' && low[i] <= '9') {
					int v = 0; size_t start = i;
					while (i < low.size() && low[i] >= '0' && low[i] <= '9') { v = v * 10 + (low[i] - '0'); i++; }
					nums[n] = v; poss[n] = (int) start; n++;
				} else i++;
			}
			if (n == 0) return;
			int global;
			if (n >= 2) {
				size_t barPos = low.find("bar");
				int barIdx = -1;
				if (barPos != std::string::npos) {
					for (int i = 0; i < n; i++) if (poss[i] > (int) barPos) { barIdx = i; break; }
					if (barIdx < 0) barIdx = n - 1;
				} else barIdx = 1;
				int stepIdx = (barIdx == 0) ? 1 : 0;
				int bar = nums[barIdx] < 1 ? 1 : (nums[barIdx] > 4 ? 4 : nums[barIdx]);
				int step = nums[stepIdx] < 1 ? 1 : (nums[stepIdx] > 16 ? 16 : nums[stepIdx]);
				global = (bar - 1) * 16 + step;
			} else {
				global = nums[0] < 1 ? 1 : (nums[0] > 64 ? 64 : nums[0]);
			}
			setValue((float) global);
		}
	};

	TropicRaine() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);

		configSwitch(CLOCK_SOURCE_PARAM, 0.f, 1.f, 0.f, "Clock source", {"Internal", "External"});
		configParam(BPM_PARAM, 30.f, 300.f, 120.f, "BPM", " BPM");
		configButton(RUN_PARAM, "Run");
		configSwitch(RUN_SOURCE_PARAM, 0.f, 1.f, 0.f, "Run source", {"Internal", "External"});

		configSwitch(PATTERN_BANK_PARAM, 0.f, BANKS - 1, 0.f, "Pattern bank", {"Afro-Caribbean", "Latin", "African-Caribbean", "Custom"});
		getParamQuantity(PATTERN_BANK_PARAM)->snapEnabled = true;
		configParam<PatternNameQuantity>(PATTERN_PARAM, 0.f, 15.f, 0.f, "Pattern");
		getParamQuantity(PATTERN_PARAM)->snapEnabled = true;
		configParam(LENGTH_PARAM, 1.f, MAX_STEPS, 16.f, "Pattern length");
		getParamQuantity(LENGTH_PARAM)->snapEnabled = true;

		// Pitch/scale
		{
			std::vector<std::string> scaleNames;
			for (auto& s : getScales()) scaleNames.push_back(s.name);
			configSwitch(SCALE_PARAM, 0.f, (float)getScales().size() - 1, 1.f, "Scale", scaleNames);
		}
		configSwitch(ROOT_PARAM, 0.f, 11.f, 0.f, "Root note", {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"});
		configParam(TRANSPOSE_SEMITONES_PARAM, -12.f, 12.f, 0.f, "Transpose semitones");
		getParamQuantity(TRANSPOSE_SEMITONES_PARAM)->snapEnabled = true;
		configParam(TRANSPOSE_OCTAVES_PARAM, -3.f, 3.f, 0.f, "Transpose octaves");
		getParamQuantity(TRANSPOSE_OCTAVES_PARAM)->snapEnabled = true;
		configParam(OCTAVE_LOW_PARAM, 1.f, 7.f, 3.f, "Octave range low");
		getParamQuantity(OCTAVE_LOW_PARAM)->snapEnabled = true;
		configParam(OCTAVE_HIGH_PARAM, 1.f, 7.f, 5.f, "Octave range high");
		getParamQuantity(OCTAVE_HIGH_PARAM)->snapEnabled = true;

		configSwitch(VARIATION_MODE_PARAM, 0.f, 3.f, 0.f, "Variation mode", {"Off", "Offset", "Multiply", "Offset + Multiply"});
		configParam(VARIATION_AMOUNT_PARAM, 0.f, 1.f, 0.f, "Variation amount", "%", 0.f, 100.f);
		configParam(SWING_PARAM, 0.f, 0.6f, 0.f, "Swing", "%", 0.f, 100.f);

		configSwitch(PATTERN_LOCK_PARAM, 0.f, 1.f, 0.f, "Pattern Lock", {"Off", "On"});
		configSwitch(PATTERN_SHIFT_PARAM, 0.f, 1.f, 0.f, "Pattern Shift", {"Off", "On"});
		configParam(PATTERN_SHIFT_BARS_PARAM, 1.f, 64.f, 4.f, "Pattern Shift Bars", " bars");
		getParamQuantity(PATTERN_SHIFT_BARS_PARAM)->snapEnabled = true;
		getParamQuantity(PATTERN_SHIFT_BARS_PARAM)->randomizeEnabled = false;

		configParam<StepBarQuantity>(EDIT_STEP_PARAM, 1.f, MAX_STEPS, 1.f, "Edit step number");
		getParamQuantity(EDIT_STEP_PARAM)->snapEnabled = true;
		configParam<NoteNameParamQuantity>(EDIT_NOTE_PARAM, 24.f, 84.f, 60.f, "Selected step note"); // C1-C6
		getParamQuantity(EDIT_NOTE_PARAM)->snapEnabled = true;
		configSwitch(EDIT_GATE_PARAM, 0.f, 1.f, 1.f, "Selected step gate", {"Off", "On"});
		configSwitch(EDIT_TIE_PARAM, 0.f, 1.f, 0.f, "Selected step tie", {"Off", "On"});
		configParam(EDIT_PROBABILITY_PARAM, 0.f, 1.f, 1.f, "Selected step probability", "%", 0.f, 100.f);
		configSwitch(EDIT_RATCHET_PARAM, 0.f, 3.f, 0.f, "Selected step ratchet", {"1", "2", "3", "4"});
		{
			std::vector<std::string> condLabels;
			for (int i = 0; i < COND_COUNT; i++)
				condLabels.push_back(trigConditionName(i));
			configSwitch(EDIT_CONDITION_PARAM, 0.f, (float)(COND_COUNT - 1), 0.f, "Selected step condition", condLabels);
		}
		paramQuantities[EDIT_CONDITION_PARAM]->snapEnabled = true;
		configParam(EDIT_BAR_PARAM, 1.f, 4.f, 1.f, "Edit bar number");
		getParamQuantity(EDIT_BAR_PARAM)->snapEnabled = true;
		configSwitch(EDIT_STEP_GHOST_PARAM, 0.f, 1.f, 0.f, "Selected step ghost", {"Off", "On"});
		for (int i = 0; i < 16; i++) {
			configSwitch(STEP_GATE_BUTTON_PARAM + i, 0.f, 1.f, 0.f, string::f("Bar step %d gate", i + 1), {"Off", "On"});
		}

		configInput(CLOCK_INPUT, "Clock input");
		configInput(RUN_INPUT, "Run input");
		configInput(RESET_INPUT, "Reset input");
		configInput(PATTERN_BANK_CV_INPUT, "Pattern bank CV input");
		configInput(PATTERN_CV_INPUT, "Pattern CV input");
		configInput(TRANSPOSE_SEMITONES_CV_INPUT, "Transpose semitones CV input");
		configInput(TRANSPOSE_OCTAVES_CV_INPUT, "Transpose octaves CV input");
		configInput(PROBABILITY_CV_INPUT, "Global probability CV input");
		configInput(RATCHET_CV_INPUT, "Ratchet CV input");
		configInput(VARIATION_AMOUNT_CV_INPUT, "Variation amount CV input");
		configInput(LENGTH_CV_INPUT, "Length CV input");
		configInput(SWING_CV_INPUT, "Swing CV input");
		configInput(RANDOMIZE_TRIGGER_INPUT, "Randomize melody trigger input");
		configInput(PATTERN_ADVANCE_TRIGGER_INPUT, "Pattern advance (next pattern) trigger input");
		configInput(FILL_CV_INPUT, "Fill CV input");

		configOutput(PITCH_OUTPUT, "Pitch CV output");
		configOutput(GATE_OUTPUT, "Gate output");
		configOutput(CLOCK_OUTPUT, "Clock output");
		configOutput(RESET_OUTPUT, "Reset output");
		configOutput(END_OF_PATTERN_OUTPUT, "End of pattern output");

		rng ^= random::u32();
		if (rng == 0) rng = 0x87654321u;
		initBanks();
		resetPatternState();
		syncEditorFromCustom();
	}

	int editStepIndex() {
		int maxStep = clamp((int)std::round(params[LENGTH_PARAM].getValue()), 1, MAX_STEPS);
		return clamp((int)std::round(params[EDIT_STEP_PARAM].getValue()) - 1, 0, maxStep - 1);
	}

	int editBarIndex() {
		return clamp((int)std::round(params[EDIT_BAR_PARAM].getValue()) - 1, 0, 3);
	}

	void saveUndoPatternSnapshot() {
		undoPatternSnapshot = customPattern;
		undoSourceName = customSourceName;
		hasUndoPatternSnapshot = true;
	}

	bool restoreUndoPatternSnapshot() {
		if (isPatternLocked()) return false;
		if (!hasUndoPatternSnapshot) return false;
		customPattern = undoPatternSnapshot;
		customSourceName = undoSourceName;
		params[PATTERN_BANK_PARAM].setValue(3.f);
		params[PATTERN_PARAM].setValue(0.f);
		hasUndoPatternSnapshot = false;
		syncEditorFromCustom();
		return true;
	}

	bool editorSynced() const {
		return lastBank != -1 && lastPattern != -1 && lastEditStep != -1 && lastEditBar != -1 && lastEditNote != -999;
	}

	void syncStepGateButtonsFromPattern() {
		int bar = editBarIndex();
		int start = bar * 16;
		int bank = bankIndex();
		int pat = patternIndex(bank);
		suppressStepButtonApply = true;
		for (int i = 0; i < 16; i++) {
			int step = start + i;
			const StepData st = getBaseStep(bank, pat, step);
			int v = st.gate ? 1 : 0;
			params[STEP_GATE_BUTTON_PARAM + i].setValue((float)v);
			lastStepGateButtons[i] = v;
			if (paramQuantities[STEP_GATE_BUTTON_PARAM + i])
				paramQuantities[STEP_GATE_BUTTON_PARAM + i]->name = string::f("Bar %d step %d gate", bar + 1, i + 1);
		}
		suppressStepButtonApply = false;
	}

	void syncEditorFromCustom() {
		int s = editStepIndex();
		int bank = bankIndex();
		int pat = patternIndex(bank);
		const StepData st = getBaseStep(bank, pat, s);
		params[EDIT_NOTE_PARAM].setValue((float)st.note);
		params[EDIT_GATE_PARAM].setValue(st.gate ? 1.f : 0.f);
		params[EDIT_TIE_PARAM].setValue(st.tie ? 1.f : 0.f);
		params[EDIT_PROBABILITY_PARAM].setValue(clampf(st.probability, 0.f, 1.f));
		params[EDIT_STEP_GHOST_PARAM].setValue(st.ghost ? 1.f : 0.f);
		params[EDIT_RATCHET_PARAM].setValue((float) clamp(st.ratchet - 1, 0, 3));
		params[EDIT_CONDITION_PARAM].setValue((float) clamp(st.condition, 0, COND_COUNT - 1));
		lastEditStep = s;
		lastEditBar = s / 16;
		lastEditNote = st.note;
		lastEditGate = st.gate ? 1 : 0;
		lastEditTie = st.tie ? 1 : 0;
		lastEditProb = st.probability;
		lastEditGhost = st.ghost ? 1 : 0;
		lastEditRatchet = clamp(st.ratchet, 1, 4);
		lastEditCondition = clamp(st.condition, 0, COND_COUNT - 1);
		lastBank = bank;
		lastPattern = pat;
		syncStepGateButtonsFromPattern();
	}

	void applyStepGateButtonsToCustom() {
		if (suppressStepButtonApply) return;
		if (!editorSynced()) {
			syncEditorFromCustom();
			return;
		}
		if (isPatternLocked()) {
			// Re-sync only if a button was actually moved while locked.
			int bar = editBarIndex();
			int bank = bankIndex();
			int pat = patternIndex(bank);
			bool differs = false;
			for (int i = 0; i < 16; i++) {
				int v = clamp((int)std::round(sanitizef(params[STEP_GATE_BUTTON_PARAM + i].getValue())), 0, 1);
				int cur = getBaseStep(bank, pat, bar * 16 + i).gate ? 1 : 0;
				if (v != cur) {
					differs = true;
					break;
				}
			}
			if (differs)
				syncStepGateButtonsFromPattern();
			return;
		}
		int bar = editBarIndex();
		int start = bar * 16;
		for (int i = 0; i < 16; i++) {
			int v = (int)std::round(params[STEP_GATE_BUTTON_PARAM + i].getValue());
			v = clamp(v, 0, 1);
			if (v == lastStepGateButtons[i]) continue;
			// Only treat as a real edit when synced (guard above).
			int bank = bankIndex();
			int pat = patternIndex(bank);
			saveUndoPatternSnapshot();
			if (bank != 3) {
				customSourceName = sourceLabelForBankPattern(bank, pat);
				for (int si = 0; si < MAX_STEPS; si++) customPattern.step[si] = getBaseStep(bank, pat, si);
				params[PATTERN_BANK_PARAM].setValue(3.f);
				params[PATTERN_PARAM].setValue(0.f);
			}
			int step = start + i;
			customPattern.step[step].gate = (v == 1);
			// If gate is turned off, keep tie/prob/ghost/note as-is; gate drives playback.
			lastStepGateButtons[i] = v;
			// Follow the edited step so detail controls point to it (no focus movement).
			params[EDIT_STEP_PARAM].setValue((float)(step + 1));
			lastEditBar = bar;
			lastEditStep = step;
			const StepData& st = customPattern.step[step];
			params[EDIT_NOTE_PARAM].setValue((float)st.note);
			params[EDIT_GATE_PARAM].setValue(st.gate ? 1.f : 0.f);
			params[EDIT_TIE_PARAM].setValue(st.tie ? 1.f : 0.f);
			params[EDIT_PROBABILITY_PARAM].setValue(clampf(st.probability, 0.f, 1.f));
			params[EDIT_STEP_GHOST_PARAM].setValue(st.ghost ? 1.f : 0.f);
			params[EDIT_RATCHET_PARAM].setValue((float) clamp(st.ratchet - 1, 0, 3));
			params[EDIT_CONDITION_PARAM].setValue((float) clamp(st.condition, 0, COND_COUNT - 1));
			lastEditNote = st.note;
			lastEditGate = st.gate ? 1 : 0;
			lastEditTie = st.tie ? 1 : 0;
			lastEditProb = st.probability;
			lastEditGhost = st.ghost ? 1 : 0;
			lastEditRatchet = clamp(st.ratchet, 1, 4);
			lastEditCondition = clamp(st.condition, 0, COND_COUNT - 1);
			lastBank = bankIndex();
			lastPattern = patternIndex(lastBank);
			return;
		}
	}

	void applyEditorToCustom() {
		applyStepGateButtonsToCustom();
		int s = editStepIndex();
		int bar = editBarIndex();
		int bank = bankIndex();
		int pat = patternIndex(bank);
		if (!editorSynced()) {
			syncEditorFromCustom();
			return;
		}
		if (bank != lastBank || pat != lastPattern) {
			syncEditorFromCustom();
			return;
		}
		if (bar != lastEditBar) {
			int barStart = bar * 16;
			int lengthNow = clamp((int)std::round(params[LENGTH_PARAM].getValue()), 1, MAX_STEPS);
			int target = clamp(barStart, 0, lengthNow - 1);
			params[EDIT_STEP_PARAM].setValue((float)(target + 1));
			lastEditBar = bar;
			s = editStepIndex();
			syncEditorFromCustom();
			return;
		}
		if (s != lastEditStep) {
			lastEditBar = s / 16;
			params[EDIT_BAR_PARAM].setValue((float)(lastEditBar + 1));
			syncEditorFromCustom();
			return;
		}
		int note = clamp((int)std::round(sanitizef(params[EDIT_NOTE_PARAM].getValue())), 24, 84);
		int gate = params[EDIT_GATE_PARAM].getValue() > 0.5f ? 1 : 0;
		int tie = params[EDIT_TIE_PARAM].getValue() > 0.5f ? 1 : 0;
		float prob = clampf(sanitizef(params[EDIT_PROBABILITY_PARAM].getValue()), 0.f, 1.f);
		int ghost = params[EDIT_STEP_GHOST_PARAM].getValue() > 0.5f ? 1 : 0;
		int ratchet = clamp((int)std::round(sanitizef(params[EDIT_RATCHET_PARAM].getValue())) + 1, 1, 4);
		int condition = clamp((int)std::round(sanitizef(params[EDIT_CONDITION_PARAM].getValue())), 0, COND_COUNT - 1);
		bool changed = (note != lastEditNote) || (gate != lastEditGate) || (tie != lastEditTie) || (std::fabs(prob - lastEditProb) > 0.0001f) || (ghost != lastEditGhost) || (ratchet != lastEditRatchet) || (condition != lastEditCondition);
		if (changed) {
			if (isPatternLocked()) {
				syncEditorFromCustom();
				return;
			}
			int bank = bankIndex();
			int pat = patternIndex(bank);
			saveUndoPatternSnapshot();
			if (bank != 3) {
				customSourceName = sourceLabelForBankPattern(bank, pat);
				for (int i = 0; i < MAX_STEPS; i++) customPattern.step[i] = getBaseStep(bank, pat, i);
			}
			customPattern.step[s].note = note;
			customPattern.step[s].gate = (gate == 1);
			customPattern.step[s].tie = (tie == 1);
			customPattern.step[s].probability = prob;
			customPattern.step[s].ghost = (ghost == 1);
			customPattern.step[s].ratchet = ratchet;
			customPattern.step[s].condition = condition;
			if (ghost == 1 && gate == 0) {
				customPattern.step[s].gate = true;
				params[EDIT_GATE_PARAM].setValue(1.f);
				gate = 1;
			}
			params[PATTERN_BANK_PARAM].setValue(3.f);
			params[PATTERN_PARAM].setValue(0.f);
			lastEditNote = note;
			lastEditGate = gate;
			lastEditTie = tie;
			lastEditProb = prob;
			lastEditGhost = ghost;
			lastEditRatchet = ratchet;
			lastEditCondition = condition;
			lastBank = 3;
			lastPattern = 0;
			syncStepGateButtonsFromPattern();
		}
	}

	void initBanks() {
		for (auto& b : banks) b.clear();
		auto add = [&](int bank, const std::string& name, const std::vector<int>& notes, const std::vector<int>& gates, const std::vector<int>& ties = {}) {
			PatternData p; p.name = name;
			for (int i = 0; i < MAX_STEPS; i++) {
				p.step[i].note = 60;
				p.step[i].gate = false;
				p.step[i].tie = false;
				p.step[i].probability = 1.f;
			}
			for (int i = 0; i < (int)notes.size() && i < MAX_STEPS; i++) p.step[i].note = clamp(notes[i], 24, 84);
			for (int i = 0; i < (int)gates.size() && i < MAX_STEPS; i++) p.step[i].gate = gates[i] != 0;
			for (int i = 0; i < (int)ties.size() && i < MAX_STEPS; i++) p.step[i].tie = ties[i] != 0;
			banks[bank].push_back(p);
		};

		// Bank 0: Afro-Caribbean (32-step phrases: bar 2 varies bar 1)
		add(0, "Son Montuno", {60, 67, 70, 72, 67, 70, 72, 67, 60, 67, 70, 72, 67, 70, 69, 67, 60, 67, 70, 72, 67, 70, 72, 74, 72, 70, 67, 65, 67, 70, 69, 67, 60, 67, 70, 72, 67, 70, 72, 67, 60, 67, 70, 72, 67, 70, 69, 67, 59, 67, 69, 72, 67, 70, 72, 74, 74, 70, 69, 65, 69, 70, 71, 67}, {1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0});
		add(0, "Rumba Tumbao", {60, 63, 67, 70, 63, 67, 70, 72, 60, 63, 67, 70, 63, 67, 65, 63, 60, 63, 67, 70, 63, 67, 70, 72, 75, 72, 70, 67, 65, 63, 62, 60, 60, 63, 67, 70, 63, 67, 70, 72, 60, 63, 67, 70, 63, 67, 65, 63, 59, 63, 66, 70, 63, 67, 70, 72, 77, 72, 72, 67, 67, 63, 64, 60}, {1, 0, 1, 0, 1, 0, 1, 1, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 1, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 1, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 1, 1, 0, 1, 0, 1, 0, 1, 0});
		add(0, "Calypso Line", {60, 64, 67, 69, 67, 64, 60, 64, 67, 69, 72, 69, 67, 64, 62, 60, 60, 64, 67, 69, 67, 64, 62, 64, 67, 69, 72, 74, 72, 69, 67, 64, 60, 64, 67, 69, 67, 64, 60, 64, 67, 69, 72, 69, 67, 64, 62, 60, 59, 64, 66, 69, 67, 64, 62, 64, 69, 69, 74, 74, 74, 69, 69, 64}, {1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 1, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 1, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0});
		add(0, "Bembe Phrase", {60, 63, 65, 67, 70, 67, 65, 63, 60, 63, 65, 67, 72, 70, 67, 65, 60, 63, 65, 67, 70, 72, 70, 67, 65, 63, 65, 67, 70, 67, 65, 63, 60, 63, 65, 67, 70, 67, 65, 63, 60, 63, 65, 67, 72, 70, 67, 65, 59, 63, 65, 67, 70, 72, 70, 67, 67, 63, 65, 69, 70, 69, 65, 65}, {1, 0, 0, 1, 0, 1, 0, 1, 1, 0, 0, 1, 0, 1, 0, 1, 1, 0, 0, 1, 0, 1, 0, 1, 1, 0, 0, 1, 0, 1, 0, 1, 1, 0, 0, 1, 0, 1, 0, 1, 1, 0, 0, 1, 0, 1, 0, 1, 1, 0, 0, 1, 0, 1, 0, 1, 1, 0, 0, 1, 0, 1, 0, 1});
		add(0, "Minor Island", {57, 60, 64, 67, 64, 60, 57, 60, 64, 67, 69, 67, 64, 60, 59, 57, 57, 60, 64, 67, 69, 67, 64, 60, 64, 67, 69, 72, 69, 67, 64, 60, 57, 60, 64, 67, 64, 60, 57, 60, 64, 67, 69, 67, 64, 60, 59, 57, 56, 60, 63, 67, 69, 67, 64, 60, 66, 67, 71, 72, 71, 67, 66, 60}, {1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0});
		add(0, "Call Response", {60, 62, 64, 67, 64, 62, 60, 60, 67, 69, 71, 72, 71, 69, 67, 67, 60, 62, 64, 67, 69, 67, 64, 62, 67, 69, 71, 72, 74, 72, 71, 69, 60, 62, 64, 67, 64, 62, 60, 60, 67, 69, 71, 72, 71, 69, 67, 67, 59, 62, 63, 67, 69, 67, 64, 62, 69, 69, 73, 72, 76, 72, 73, 69}, {1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0});
		add(0, "Shiko Groove", {60, 63, 67, 63, 70, 67, 63, 60, 62, 65, 69, 65, 72, 69, 65, 62, 60, 63, 67, 70, 67, 63, 60, 63, 65, 69, 72, 69, 65, 62, 60, 58, 60, 63, 67, 63, 70, 67, 63, 60, 62, 65, 69, 65, 72, 69, 65, 62, 59, 63, 66, 70, 67, 63, 60, 63, 67, 69, 74, 69, 65, 64, 60, 60}, {1, 0, 1, 0, 0, 1, 0, 1, 1, 0, 1, 0, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 0, 1, 1, 0, 1, 0, 0, 1, 0, 1, 1, 0, 1, 0, 0, 1, 0, 1, 1, 0, 1, 0, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 0, 1, 1, 0, 1, 0, 0, 1, 0, 1});
		add(0, "Yoruba Pulse", {60, 62, 63, 67, 63, 62, 60, 63, 67, 70, 72, 70, 67, 63, 62, 60, 60, 62, 63, 67, 70, 67, 63, 62, 63, 67, 70, 72, 70, 67, 63, 60, 60, 62, 63, 67, 63, 62, 60, 63, 67, 70, 72, 70, 67, 63, 62, 60, 59, 62, 62, 67, 70, 67, 63, 62, 65, 67, 72, 72, 72, 67, 63, 62}, {1, 0, 1, 0, 1, 0, 0, 1, 1, 0, 1, 0, 1, 0, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 0, 1, 1, 0, 1, 0, 1, 0, 0, 1, 1, 0, 1, 0, 1, 0, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 0, 1});

		// Bank 1: Latin (32-step phrases)
		add(1, "Salsa Piano", {60, 64, 67, 72, 67, 64, 60, 64, 67, 71, 72, 71, 67, 64, 62, 64, 60, 64, 67, 72, 74, 72, 71, 67, 69, 71, 72, 71, 67, 64, 62, 60, 60, 64, 67, 72, 67, 64, 60, 64, 67, 71, 72, 71, 67, 64, 62, 64, 59, 64, 66, 72, 74, 72, 71, 67, 71, 71, 74, 71, 69, 64, 64, 60}, {1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0});
		add(1, "Bossa Steps", {60, 64, 67, 71, 67, 64, 60, 62, 64, 67, 71, 74, 71, 67, 64, 62, 60, 64, 67, 71, 69, 67, 64, 62, 64, 67, 71, 74, 72, 71, 67, 64, 60, 64, 67, 71, 67, 64, 60, 62, 64, 67, 71, 74, 71, 67, 64, 62, 59, 64, 67, 71, 69, 67, 64, 62, 66, 67, 71, 76, 72, 73, 67, 64}, {1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 0}, {0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0});
		add(1, "Mambo Riff", {60, 60, 67, 67, 70, 70, 67, 65, 60, 60, 67, 67, 72, 70, 67, 65, 60, 62, 67, 67, 70, 72, 70, 67, 65, 65, 67, 67, 72, 70, 67, 65, 60, 60, 67, 67, 70, 70, 67, 65, 60, 60, 67, 67, 72, 70, 67, 65, 59, 62, 66, 67, 70, 72, 70, 67, 67, 65, 69, 67, 74, 70, 69, 65}, {1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0});
		add(1, "Samba Melody", {60, 62, 64, 67, 69, 67, 64, 62, 60, 64, 67, 72, 69, 67, 64, 62, 60, 62, 64, 67, 69, 71, 69, 67, 64, 67, 69, 72, 71, 69, 67, 64, 60, 62, 64, 67, 69, 67, 64, 62, 60, 64, 67, 72, 69, 67, 64, 62, 59, 62, 64, 67, 69, 71, 69, 67, 66, 69, 69, 74, 71, 71, 67, 66}, {1, 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1, 1, 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1, 1, 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1, 1, 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1});
		add(1, "Cha-Cha Phrase", {60, 64, 67, 64, 69, 67, 64, 67, 60, 64, 67, 64, 72, 69, 67, 64, 60, 64, 67, 69, 72, 69, 67, 64, 62, 64, 67, 69, 67, 64, 62, 60, 60, 64, 67, 64, 69, 67, 64, 67, 60, 64, 67, 64, 72, 69, 67, 64, 59, 64, 66, 69, 72, 69, 67, 64, 64, 64, 69, 69, 69, 64, 64, 60}, {1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0});
		add(1, "Tresillo Lead", {60, 67, 72, 67, 63, 70, 67, 63, 60, 67, 72, 74, 72, 67, 63, 60, 60, 67, 72, 75, 72, 70, 67, 63, 60, 67, 70, 72, 70, 67, 63, 60, 60, 67, 72, 67, 63, 70, 67, 63, 60, 67, 72, 74, 72, 67, 63, 60, 59, 67, 72, 75, 72, 70, 67, 63, 62, 67, 70, 74, 70, 69, 63, 60}, {1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 0});
		add(1, "Bolero Arc", {60, 64, 67, 69, 72, 69, 67, 64, 60, 64, 67, 69, 67, 64, 62, 60, 62, 65, 69, 72, 74, 72, 69, 65, 64, 67, 69, 72, 69, 67, 64, 62, 60, 64, 67, 69, 72, 69, 67, 64, 60, 64, 67, 69, 67, 64, 62, 60, 61, 65, 69, 72, 74, 72, 69, 65, 66, 67, 69, 74, 69, 69, 64, 64}, {1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1}, {0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0});
		add(1, "Cumbia Walk", {60, 64, 67, 64, 60, 64, 67, 69, 67, 64, 62, 64, 67, 64, 62, 60, 60, 64, 67, 69, 72, 69, 67, 64, 67, 65, 64, 62, 64, 62, 60, 57, 60, 64, 67, 64, 60, 64, 67, 69, 67, 64, 62, 64, 67, 64, 62, 60, 59, 64, 66, 69, 72, 69, 67, 64, 69, 65, 66, 62, 66, 62, 62, 57}, {1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0});

		add(1, "Cumbia Accordion", {57, 57, 60, 60, 64, 64, 60, 60, 65, 65, 64, 64, 60, 60, 57, 57, 57, 57, 60, 60, 64, 64, 67, 67, 69, 69, 67, 67, 64, 64, 60, 60, 57, 57, 60, 60, 64, 64, 60, 60, 65, 65, 64, 64, 60, 60, 57, 57, 55, 55, 59, 59, 62, 62, 64, 64, 67, 67, 64, 64, 62, 62, 59, 59}, {1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0});
		add(1, "Cumbia Bass", {45, 45, 45, 45, 45, 45, 52, 52, 45, 45, 45, 45, 45, 45, 52, 52, 45, 45, 45, 45, 45, 45, 52, 52, 45, 45, 45, 45, 45, 45, 52, 52, 50, 50, 50, 50, 50, 50, 57, 57, 50, 50, 50, 50, 50, 50, 57, 57, 52, 52, 52, 52, 52, 52, 59, 59, 52, 52, 52, 52, 52, 52, 59, 59}, {1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0});
		add(1, "Cumbia Flute", {69, 69, 69, 72, 72, 72, 74, 74, 72, 72, 72, 69, 69, 69, 67, 67, 69, 69, 69, 72, 72, 72, 76, 76, 74, 74, 74, 72, 72, 72, 69, 69, 69, 69, 69, 72, 72, 72, 74, 74, 72, 72, 72, 69, 69, 69, 67, 67, 67, 67, 67, 71, 71, 71, 74, 74, 76, 76, 76, 74, 74, 74, 72, 72}, {1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0});

		// Bank 2: African-Caribbean dance (32-step phrases)
		add(2, "Highlife Line", {60, 64, 67, 69, 72, 69, 67, 64, 62, 65, 69, 72, 69, 65, 62, 60, 60, 64, 67, 69, 72, 74, 72, 69, 67, 69, 72, 69, 67, 64, 62, 60, 60, 64, 67, 69, 72, 69, 67, 64, 62, 65, 69, 72, 69, 65, 62, 60, 59, 64, 66, 69, 72, 74, 72, 69, 69, 69, 74, 69, 69, 64, 64, 60}, {1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0});
		add(2, "Soukous Run", {60, 62, 64, 67, 69, 67, 64, 62, 64, 67, 69, 72, 74, 72, 69, 67, 60, 62, 64, 67, 69, 71, 72, 71, 69, 67, 64, 62, 64, 67, 69, 67, 60, 62, 64, 67, 69, 67, 64, 62, 64, 67, 69, 72, 74, 72, 69, 67, 59, 62, 63, 67, 69, 71, 72, 71, 71, 69, 66, 62, 66, 69, 71, 67}, {1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0});
		add(2, "Reggaeton Hook", {60, 63, 67, 63, 70, 67, 63, 60, 60, 63, 67, 70, 67, 63, 62, 60, 60, 63, 67, 70, 72, 70, 67, 63, 65, 63, 67, 70, 67, 63, 60, 58, 60, 63, 67, 63, 70, 67, 63, 60, 60, 63, 67, 70, 67, 63, 62, 60, 59, 63, 67, 70, 72, 70, 67, 63, 67, 63, 67, 72, 67, 65, 60, 58}, {1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 1, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 1, 1, 0, 0, 1, 0, 1, 0, 0});
		add(2, "Afro 6-8", {60, 63, 67, 70, 67, 63, 60, 63, 67, 70, 72, 70, 67, 63, 60, 58, 60, 63, 67, 70, 72, 70, 67, 63, 65, 67, 70, 67, 63, 60, 58, 60, 60, 63, 67, 70, 67, 63, 60, 63, 67, 70, 72, 70, 67, 63, 60, 58, 59, 63, 67, 70, 72, 70, 67, 63, 65, 69, 70, 69, 63, 60, 60, 60}, {1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0});
		add(2, "Kompa Melody", {60, 64, 67, 69, 67, 64, 60, 64, 69, 72, 74, 72, 69, 67, 64, 60, 62, 65, 69, 72, 69, 65, 62, 65, 67, 69, 72, 74, 72, 69, 67, 64, 60, 64, 67, 69, 67, 64, 60, 64, 69, 72, 74, 72, 69, 67, 64, 60, 61, 65, 68, 72, 69, 65, 62, 65, 69, 69, 74, 74, 74, 69, 69, 64}, {1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 1, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 1, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0});
		add(2, "Dancehall Chant", {60, 60, 63, 60, 67, 65, 63, 60, 60, 60, 63, 60, 70, 67, 63, 60, 60, 60, 63, 65, 67, 65, 63, 60, 63, 63, 65, 67, 70, 67, 65, 63, 60, 60, 63, 60, 67, 65, 63, 60, 60, 60, 63, 60, 70, 67, 63, 60, 59, 60, 62, 65, 67, 65, 63, 60, 65, 63, 67, 67, 72, 67, 67, 63}, {1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0});
		add(2, "Zouk Lift", {60, 63, 67, 70, 72, 70, 67, 63, 60, 63, 67, 70, 67, 63, 60, 58, 60, 63, 67, 70, 72, 74, 72, 70, 67, 70, 67, 63, 62, 63, 67, 60, 60, 63, 67, 70, 72, 70, 67, 63, 60, 63, 67, 70, 67, 63, 60, 58, 59, 63, 66, 70, 72, 74, 72, 70, 69, 70, 69, 63, 64, 63, 67, 62}, {1, 0, 1, 0, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 0, 1, 1, 0, 1, 0, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 0, 1, 1, 0, 1, 0, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 0, 1, 1, 0, 1, 0, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 0, 1});
		add(2, "Soca Climb", {60, 64, 67, 69, 72, 74, 72, 69, 67, 69, 67, 64, 62, 64, 67, 60, 60, 64, 67, 69, 72, 76, 74, 72, 69, 72, 69, 67, 64, 67, 64, 60, 60, 64, 67, 69, 72, 74, 72, 69, 67, 69, 67, 64, 62, 64, 67, 60, 59, 64, 66, 69, 72, 76, 74, 72, 71, 72, 71, 67, 66, 67, 66, 60}, {1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0});

		// Bank 3: Custom
		banks[3].clear();
		PatternData custom;
		custom.name = "Custom 1";
		for (int i = 0; i < MAX_STEPS; i++) {
			custom.step[i].note = 60;
			custom.step[i].gate = false;
			custom.step[i].tie = false;
			custom.step[i].probability = 1.f;
			custom.step[i].ghost = false;
		}
		// A simple default melody so it makes sound immediately
		int initNotes[16] = {60,62,64,67, 64,62,60,62, 64,67,69,67, 64,62,60,60};
		int initGates[16] = {1,0,1,0, 1,0,1,0, 1,0,1,0, 1,0,1,0};
		for (int i = 0; i < 16; i++) { custom.step[i].note = initNotes[i]; custom.step[i].gate = initGates[i] != 0; }
		banks[3].push_back(custom);
		customPattern = banks[3][0];
	}

	bool isPatternLocked() {
		return params[PATTERN_LOCK_PARAM].getValue() > 0.5f;
	}

	std::string bankName(int bank) const {
		static const char* names[BANKS] = {"Afro-Caribbean", "Latin", "African-Caribbean", "Custom"};
		int b = clamp(bank, 0, BANKS - 1);
		return names[b];
	}

	std::string patternName(int bank, int pat) const {
		int b = clamp(bank, 0, BANKS - 1);
		if (banks[b].empty()) return "Pattern 1";
		int p = clamp(pat, 0, (int)banks[b].size() - 1);
		if (banks[b][p].name.empty()) return string::f("Pattern %d", p + 1);
		return banks[b][p].name;
	}

	std::string sourceLabelForBankPattern(int bank, int pat) const {
		int b = clamp(bank, 0, BANKS - 1);
		if (b == 3) return "Fresh custom pattern";
		return "Derived from " + bankName(b) + " — " + patternName(b, pat);
	}

	int rawBankIndex() {
		int b = (int)std::round(sanitizef(params[PATTERN_BANK_PARAM].getValue()));
		if (inputs[PATTERN_BANK_CV_INPUT].isConnected()) {
			float v = clampf(sanitizef(inputs[PATTERN_BANK_CV_INPUT].getVoltage()) / 10.f, 0.f, 1.f);
			b = (int)std::floor(v * BANKS);
		}
		return clamp(b, 0, BANKS - 1);
	}

	int rawPatternIndex(int bank) {
		int count = std::max(1, (int)banks[clamp(bank, 0, BANKS - 1)].size());
		int p = (int)std::round(sanitizef(params[PATTERN_PARAM].getValue()));
		if (inputs[PATTERN_CV_INPUT].isConnected()) {
			float v = clampf(sanitizef(inputs[PATTERN_CV_INPUT].getVoltage()) / 10.f, 0.f, 1.f);
			p = (int)std::floor(v * count);
		}
		if (p >= count) p = count - 1;
		return clamp(p, 0, count - 1);
	}

	void captureLockedSelection() {
		lockedBank = rawBankIndex();
		lockedPattern = rawPatternIndex(lockedBank);
		lockedValid = true;
	}

	int bankIndex() {
		if (isPatternLocked()) {
			if (!lockedValid)
				captureLockedSelection();
			return clamp(lockedBank, 0, BANKS - 1);
		}
		return rawBankIndex();
	}

	int patternIndex(int bank) {
		if (isPatternLocked()) {
			if (!lockedValid)
				captureLockedSelection();
			int lockedB = clamp(lockedBank, 0, BANKS - 1);
			int count = std::max(1, (int)banks[lockedB].size());
			return clamp(lockedPattern, 0, count - 1);
		}
		int count = std::max(1, (int)banks[clamp(bank, 0, BANKS - 1)].size());
		int p = rawPatternIndex(bank);
		int off = ((patternAdvanceOffset % count) + count) % count;
		return (p + off) % count;
	}

	int computeEffectiveLength() {
		int base = (int)std::round(sanitizef(params[LENGTH_PARAM].getValue()));
		if (inputs[LENGTH_CV_INPUT].isConnected()) {
			float v = clampf(sanitizef(inputs[LENGTH_CV_INPUT].getVoltage()) / 10.f, -1.f, 1.f);
			base += (int)std::round(v * 63.f);
		}
		return clamp(base, 1, MAX_STEPS);
	}

	float computeEffectiveSwing() {
		float swing = clampf(sanitizef(params[SWING_PARAM].getValue()), 0.f, 0.6f);
		if (inputs[SWING_CV_INPUT].isConnected()) {
			float v = clampf(sanitizef(inputs[SWING_CV_INPUT].getVoltage()) / 10.f, -1.f, 1.f);
			swing = clampf(swing + v * 0.6f, 0.f, 0.6f);
		}
		return swing;
	}

	void randomizeCustomMelody() {
		if (isPatternLocked())
			return;
		saveUndoPatternSnapshot();
		int root = (int)std::round(sanitizef(params[ROOT_PARAM].getValue()));
		for (int i = 0; i < MAX_STEPS; i++) {
			customPattern.step[i].gate = (rand01() < 0.25f);
			customPattern.step[i].tie = false;
			customPattern.step[i].probability = 1.f;
			customPattern.step[i].ghost = false;
			customPattern.step[i].ratchet = 1;
			customPattern.step[i].condition = COND_ALWAYS;
			int degree = (int)std::floor(rand01() * 12.f);
			customPattern.step[i].note = clamp(48 + root + degree, 24, 84);
		}
		params[PATTERN_BANK_PARAM].setValue(3.f);
		params[PATTERN_PARAM].setValue(0.f);
		syncEditorFromCustom();
	}

	void createShiftedPattern() {
		// Raine creation is exactly its existing randomize logic.
		randomizeCustomMelody();
	}

	void clearRatchetSchedule() {
		ratchetActive = false;
		ratchetPulsesLeft = 0;
		ratchetCountdown = 0.f;
		ratchetGateRemaining = 0.f;
		ratchetPulseInterval = 0.f;
		ratchetPulseGate = 0.f;
	}

	float rand01() {
		rng = rng * 1664525u + 1013904223u;
		return (float)(rng & 0x00FFFFFFu) / (float)0x01000000u;
	}

	StepData getBaseStep(int bank, int pat, int step) const {
		int s = clamp(step, 0, MAX_STEPS - 1);
		if (bank == 3) return customPattern.step[s];
		int b = clamp(bank, 0, BANKS - 1);
		if (banks[b].empty()) {
			StepData d; d.note = 60; d.gate = false; d.tie = false; d.probability = 1.f; return d;
		}
		int pIndex = clamp(pat, 0, (int)banks[b].size() - 1);
		// Preset patterns authored as full 64-step patterns.
		// Steps 1-32 are the main phrase, steps 33-64 are a varied phrase.
		return banks[b][pIndex].step[s];
	}

	static bool euclideanHit(int step, int pulses, int length) {
		if (length <= 0) return false;
		pulses = clamp(pulses, 0, length);
		if (pulses <= 0) return false;
		if (pulses >= length) return true;
		return ((step * pulses) % length) < pulses;
	}

	StepData stepDataFor(int bank, int pat, int step, int length) {
		int mode = (int)std::round(params[VARIATION_MODE_PARAM].getValue());
		float amt = clampf(sanitizef(params[VARIATION_AMOUNT_PARAM].getValue()), 0.f, 1.f);
		if (inputs[VARIATION_AMOUNT_CV_INPUT].isConnected())
			amt = clampf(amt + clampf(sanitizef(inputs[VARIATION_AMOUNT_CV_INPUT].getVoltage()) / 10.f, -1.f, 1.f), 0.f, 1.f);
		int srcStep = step;
		if (mode == 1 || mode == 3) {
			int maxOffset = std::max(1, length / 2);
			int offset = (int)std::round(amt * maxOffset * 0.5f);
			srcStep = (step - offset) % length;
			if (srcStep < 0) srcStep += length;
		}
		StepData st = getBaseStep(bank, pat, srcStep);
		if (mode == 2 || mode == 3) {
			int baseGates = 0;
			for (int i = 0; i < length; i++) if (getBaseStep(bank, pat, i).gate) baseGates++;
			if (baseGates <= 0) baseGates = 1;
			int extra = (int)std::round(amt * std::max(1, length / 4));
			int pulses = clamp(baseGates + extra, 1, length);
			bool euc = euclideanHit(step % length, pulses, length);
			if (amt >= 0.001f) {
				if (amt < 0.5f) st.gate = st.gate || (euc && (step % 3 == 0));
				else st.gate = st.gate || euc;
			}
		}
		return st;
	}

	int computeOutputMidi(const StepData& st) {
		int root = (int)std::round(params[ROOT_PARAM].getValue());
		int scaleIndex = (int)std::round(params[SCALE_PARAM].getValue());
		int semi = (int)std::round(params[TRANSPOSE_SEMITONES_PARAM].getValue());
		if (inputs[TRANSPOSE_SEMITONES_CV_INPUT].isConnected()) semi += (int)std::round(sanitizef(inputs[TRANSPOSE_SEMITONES_CV_INPUT].getVoltage()));
		semi = clamp(semi, -24, 24);
		int oct = (int)std::round(params[TRANSPOSE_OCTAVES_PARAM].getValue());
		if (inputs[TRANSPOSE_OCTAVES_CV_INPUT].isConnected()) oct += (int)std::round(sanitizef(inputs[TRANSPOSE_OCTAVES_CV_INPUT].getVoltage()));
		oct = clamp(oct, -5, 5);
		int lowOct = (int)std::round(params[OCTAVE_LOW_PARAM].getValue());
		int highOct = (int)std::round(params[OCTAVE_HIGH_PARAM].getValue());
		if (lowOct > highOct) std::swap(lowOct, highOct);
		int lowMidi = clamp(lowOct * 12 + 12, 24, 108); // C1..C8
		int highMidi = clamp(highOct * 12 + 12 + 11, 24, 119); // up to B

		int midi = st.note + semi + oct * 12;
		// keep relative to root by quantizing in selected key
		midi = quantizeToScale(midi, root, scaleIndex, lowMidi, highMidi);
		return clamp(midi, lowMidi, highMidi);
	}

	bool shouldRun() {
		bool runSourceExternal = params[RUN_SOURCE_PARAM].getValue() > 0.5f;
		if (runSourceExternal) return inputs[RUN_INPUT].getVoltage() >= 1.f;
		return running;
	}

	void resetPatternState() {
		currentStep = 0;
		phase = 0.f;
		loopCount = 0;
		for (int i = 0; i < MAX_STEPS; i++)
			lastStepPlayed[i] = false;
		gateHeld = false;
		tieActive = false;
		clearRatchetSchedule();
		resetOutPulse.trigger(0.001f);
	}

	void advanceStep() {
		// Pattern Shift counter: counts fired steps only while Shift is
		// On and unlocked. On reaching Bars x 16 steps, create a new
		// pattern and hear it from the current step onward.
		{
			bool shiftOn = params[PATTERN_SHIFT_PARAM].getValue() > 0.5f;
			bool locked = isPatternLocked();
			if (shiftOn && !locked) {
				shiftBarCounter++;
				int bars = clamp((int)std::round(sanitizef(params[PATTERN_SHIFT_BARS_PARAM].getValue())), 1, 64);
				if (shiftBarCounter >= bars * 16) {
					shiftBarCounter = 0;
					createShiftedPattern();
				}
			}
		}

		heldLength = computeEffectiveLength();
		if (currentStep >= heldLength)
			currentStep = 0;
		int bank = bankIndex();
		int pat = patternIndex(bank);
		int length = heldLength;

		// Measure this step's duration for optional ratchet subdivision.
		float bpmNow = clampf(sanitizef(params[BPM_PARAM].getValue()), 30.f, 300.f);
		float nominalStepSec = 60.f / (bpmNow * 4.f);
		float stepDurSec = clampf(timeSinceLastAdvance > 0.001f ? timeSinceLastAdvance : nominalStepSec, 0.005f, 2.f);
		timeSinceLastAdvance = 0.f;
		clearRatchetSchedule();

		StepData st = stepDataFor(bank, pat, currentStep, length);
		float prob = clampf(st.probability, 0.f, 1.f);
		if (inputs[PROBABILITY_CV_INPUT].isConnected())
			prob *= clampf(sanitizef(inputs[PROBABILITY_CV_INPUT].getVoltage()) / 10.f, 0.f, 1.f);
		if (st.ghost) prob *= 0.35f;
		bool condPass = true;
		{
			int cond = clamp(st.condition, 0, COND_COUNT - 1);
			bool fillActive = inputs[FILL_CV_INPUT].isConnected() && sanitizef(inputs[FILL_CV_INPUT].getVoltage()) >= 1.f;
			bool prevPlayed = lastStepPlayed[currentStep];
			switch (cond) {
				case COND_ALWAYS: condPass = true; break;
				case COND_1_2: condPass = (loopCount % 2) == 0; break;
				case COND_2_2: condPass = (loopCount % 2) == 1; break;
				case COND_1_4: condPass = (loopCount % 4) == 0; break;
				case COND_2_4: condPass = (loopCount % 4) == 1; break;
				case COND_3_4: condPass = (loopCount % 4) == 2; break;
				case COND_4_4: condPass = (loopCount % 4) == 3; break;
				case COND_FILL: condPass = fillActive; break;
				case COND_NOT_FILL: condPass = !fillActive; break;
				case COND_PRE: condPass = prevPlayed; break;
				case COND_NOT_PRE: condPass = !prevPlayed; break;
				case COND_1ST: condPass = (loopCount == 0); break;
				case COND_NOT_1ST: condPass = (loopCount != 0); break;
				default: condPass = true; break;
			}
		}
		bool fireGate = st.gate && condPass && (rand01() <= prob);
		lastStepPlayed[currentStep] = fireGate;

		if (fireGate) {
			int midi = computeOutputMidi(st);
			if (st.tie && gateHeld) {
				// Tie with gate: keep same held note/gate (legato)
				// Update pitch only if different? keep held note for stability.
			} else {
				lastHeldMidi = midi;
				gateHeld = true;
				retriggerPulse.trigger(0.001f);
				// Tempo-relative ratchet: divide this step evenly, gate
				// high for the first half of each sub-pulse.
				int rat = clamp(st.ratchet, 1, 4);
				if (inputs[RATCHET_CV_INPUT].isConnected())
					rat = clamp(rat + (int)std::round(sanitizef(inputs[RATCHET_CV_INPUT].getVoltage())), 1, 4);
				if (rat > 1) {
					ratchetActive = true;
					ratchetPulsesLeft = rat;
					ratchetPulseInterval = stepDurSec / (float) rat;
					ratchetPulseGate = ratchetPulseInterval * 0.5f;
					ratchetCountdown = 0.f;
					ratchetGateRemaining = 0.f;
				}
			}
			tieActive = st.tie;
		} else if (st.tie && gateHeld) {
			// Tie step with no new gate: continue holding
			tieActive = true;
		} else {
			gateHeld = false;
			tieActive = false;
		}

		clockOutPulse.trigger(0.001f);
		currentStep++;
		if (currentStep >= length) {
			currentStep = 0;
			loopCount++;
			eopOutPulse.trigger(0.001f);
		}
		heldSwing = computeEffectiveSwing();
	}

	void process(const ProcessArgs& args) override {
		// Pattern Lock capture edge, Pattern Shift enable edge, and
		// Pattern Shift Bars changes take effect before editing and
		// playback decisions this block.
		{
			bool lockNow = isPatternLocked();
			if (lockNow && !prevPatternLock)
				captureLockedSelection();
			if (!lockNow)
				lockedValid = false;
			prevPatternLock = lockNow;

			bool shiftNow = params[PATTERN_SHIFT_PARAM].getValue() > 0.5f;
			if (shiftNow && !prevShiftOn)
				shiftBarCounter = 0;
			prevShiftOn = shiftNow;

			int barsNow = clamp((int)std::round(sanitizef(params[PATTERN_SHIFT_BARS_PARAM].getValue())), 1, 64);
			if (barsNow != prevShiftBars) {
				shiftBarCounter = 0;
				prevShiftBars = barsNow;
			}
		}

		applyEditorToCustom();

		if (runButtonTrigger.process(params[RUN_PARAM].getValue() > 0.5f)) {
			running = !running;
		}

		bool doReset = resetTrigger.process(sanitizef(inputs[RESET_INPUT].getVoltage()));
		if (doReset) {
			resetPatternState();
		}

		// Randomize and Pattern Advance triggers, before clock advance so
		// an aligned gate affects the step it arrives with. Both are
		// consumed and blocked while Pattern Lock is on.
		if (randomizeTrigger.process(sanitizef(inputs[RANDOMIZE_TRIGGER_INPUT].getVoltage()))) {
			if (!isPatternLocked())
				randomizeCustomMelody();
		}
		if (patternAdvanceTrigger.process(sanitizef(inputs[PATTERN_ADVANCE_TRIGGER_INPUT].getVoltage()))) {
			if (!isPatternLocked()) {
				patternAdvanceOffset++;
				if (patternAdvanceOffset > 1000000)
					patternAdvanceOffset = 0;
			}
		}

		timeSinceLastAdvance = std::min(timeSinceLastAdvance + args.sampleTime, 2.f);

		bool extClock = params[CLOCK_SOURCE_PARAM].getValue() > 0.5f;
		bool runNow = shouldRun();
		if (currentStep >= heldLength) currentStep = 0;

		if (extClock) {
			bool clockEdge = clockTrigger.process(sanitizef(inputs[CLOCK_INPUT].getVoltage()));
			if (clockEdge && runNow) {
				advanceStep();
			}
		} else {
			if (runNow) {
				float bpm = clampf(params[BPM_PARAM].getValue(), 30.f, 300.f);
				float hz = bpm / 60.f * 4.f; // 16th-note base
				phase += hz * args.sampleTime;
				float swing = heldSwing;
				float threshold = ((currentStep % 2) == 1) ? (1.f + swing) : 1.f;
				if (threshold < 0.1f) threshold = 0.1f;
				while (phase >= threshold) {
					phase -= threshold;
					advanceStep();
					threshold = ((currentStep % 2) == 1) ? (1.f + swing) : 1.f;
					if (threshold < 0.1f) threshold = 0.1f;
				}
			}
		}

		// Ratchet scheduler: tempo-relative pulses within the fired step.
		bool ratchetGateHigh = false;
		if (ratchetActive) {
			if (ratchetGateRemaining > 0.f) {
				ratchetGateHigh = true;
				ratchetGateRemaining -= args.sampleTime;
			}
			else if (ratchetPulsesLeft > 0) {
				ratchetCountdown -= args.sampleTime;
				if (ratchetCountdown <= 0.f) {
					ratchetGateHigh = true;
					ratchetGateRemaining = ratchetPulseGate;
					ratchetCountdown = ratchetPulseInterval;
					ratchetPulsesLeft--;
				}
			}
		}

		bool retrigActive = retriggerPulse.process(args.sampleTime);
		bool gateOut = runNow && gateHeld && (ratchetActive ? ratchetGateHigh : !retrigActive);
		outputs[GATE_OUTPUT].setVoltage(gateOut ? 10.f : 0.f);
		outputs[PITCH_OUTPUT].setVoltage((lastHeldMidi - 60) / 12.f);

		outputs[CLOCK_OUTPUT].setVoltage(clockOutPulse.process(args.sampleTime) ? 10.f : 0.f);
		outputs[RESET_OUTPUT].setVoltage(resetOutPulse.process(args.sampleTime) ? 10.f : 0.f);
		outputs[END_OF_PATTERN_OUTPUT].setVoltage(eopOutPulse.process(args.sampleTime) ? 10.f : 0.f);
	}

	json_t* dataToJson() override {
		applyEditorToCustom();
		json_t* rootJ = json_object();
		json_object_set_new(rootJ, "running", json_boolean(running));
		json_object_set_new(rootJ, "currentStep", json_integer(currentStep));
		json_t* steps = json_array();
		for (int i = 0; i < MAX_STEPS; i++) {
			json_t* st = json_object();
			json_object_set_new(st, "note", json_integer(customPattern.step[i].note));
			json_object_set_new(st, "gate", json_boolean(customPattern.step[i].gate));
			json_object_set_new(st, "tie", json_boolean(customPattern.step[i].tie));
			json_object_set_new(st, "probability", json_real(customPattern.step[i].probability));
			json_object_set_new(st, "ghost", json_boolean(customPattern.step[i].ghost));
			json_object_set_new(st, "ratchet", json_integer(customPattern.step[i].ratchet));
			json_object_set_new(st, "condition", json_integer(customPattern.step[i].condition));
			json_array_append_new(steps, st);
		}
		json_object_set_new(rootJ, "customPattern", steps);
		json_object_set_new(rootJ, "customSourceName", json_string(customSourceName.c_str()));
		json_object_set_new(rootJ, "shiftBarCounter", json_integer(shiftBarCounter));
		json_object_set_new(rootJ, "patternAdvanceOffset", json_integer(patternAdvanceOffset));
		json_object_set_new(rootJ, "lockedBank", json_integer(lockedBank));
		json_object_set_new(rootJ, "lockedPattern", json_integer(lockedPattern));
		json_object_set_new(rootJ, "lockedValid", json_boolean(lockedValid));
		return rootJ;
	}

	void dataFromJson(json_t* rootJ) override {
		if (!rootJ) return;
		json_t* r = json_object_get(rootJ, "running");
		if (r) running = json_boolean_value(r);
		json_t* csn = json_object_get(rootJ, "customSourceName");
		if (csn && json_is_string(csn)) customSourceName = json_string_value(csn);
		else customSourceName = "Fresh custom pattern";
		json_t* cs = json_object_get(rootJ, "currentStep");
		if (cs) currentStep = clamp((int)json_integer_value(cs), 0, MAX_STEPS - 1);
		json_t* steps = json_object_get(rootJ, "customPattern");
		if (steps && json_is_array(steps)) {
			for (int i = 0; i < MAX_STEPS && i < (int)json_array_size(steps); i++) {
				json_t* st = json_array_get(steps, i);
				if (!st || !json_is_object(st)) continue;
				json_t* n = json_object_get(st, "note");
				json_t* g = json_object_get(st, "gate");
				json_t* t = json_object_get(st, "tie");
				json_t* p = json_object_get(st, "probability");
				json_t* gh = json_object_get(st, "ghost");
				json_t* rat = json_object_get(st, "ratchet");
				json_t* cond = json_object_get(st, "condition");
				if (n && json_is_integer(n)) customPattern.step[i].note = clamp((int)json_integer_value(n), 24, 84);
				if (g) customPattern.step[i].gate = json_boolean_value(g);
				if (t) customPattern.step[i].tie = json_boolean_value(t);
				if (p && (json_is_real(p) || json_is_integer(p))) customPattern.step[i].probability = clampf((float)json_number_value(p), 0.f, 1.f);
				if (gh) customPattern.step[i].ghost = json_boolean_value(gh);
				// Missing ratchet in older files defaults to 1.
				customPattern.step[i].ratchet = (rat && json_is_integer(rat)) ? clamp((int)json_integer_value(rat), 1, 4) : 1;
				// Missing condition in older files defaults to Always.
				customPattern.step[i].condition = (cond && json_is_integer(cond)) ? clamp((int)json_integer_value(cond), 0, COND_COUNT - 1) : COND_ALWAYS;
			}
		}
		{
			json_t* v = json_object_get(rootJ, "shiftBarCounter");
			if (v && json_is_integer(v)) shiftBarCounter = clamp((int)json_integer_value(v), 0, 1024);
			v = json_object_get(rootJ, "patternAdvanceOffset");
			if (v && json_is_integer(v)) patternAdvanceOffset = clamp((int)json_integer_value(v), 0, 1000000);
			v = json_object_get(rootJ, "lockedBank");
			if (v && json_is_integer(v)) lockedBank = clamp((int)json_integer_value(v), 0, BANKS - 1);
			v = json_object_get(rootJ, "lockedPattern");
			if (v && json_is_integer(v)) lockedPattern = clamp((int)json_integer_value(v), 0, 7);
			v = json_object_get(rootJ, "lockedValid");
			if (v && json_is_boolean(v)) lockedValid = json_boolean_value(v);
		}
		prevPatternLock = isPatternLocked();
		prevShiftOn = params[PATTERN_SHIFT_PARAM].getValue() > 0.5f;
		prevShiftBars = clamp((int)std::round(sanitizef(params[PATTERN_SHIFT_BARS_PARAM].getValue())), 1, 64);
		heldLength = computeEffectiveLength();
		heldSwing = computeEffectiveSwing();
		// reset transients
		loopCount = 0;
		for (int i = 0; i < MAX_STEPS; i++)
			lastStepPlayed[i] = false;
		gateHeld = false;
		tieActive = false;
		clearRatchetSchedule();
		timeSinceLastAdvance = 0.f;
		phase = 0.f;
		if (currentStep >= heldLength) currentStep = 0;
		syncEditorFromCustom();
	}

	void onReset(const Module::ResetEvent& e) override {
		Module::onReset(e);
		loopCount = 0;
		for (int i = 0; i < MAX_STEPS; i++)
			lastStepPlayed[i] = false;
		shiftBarCounter = 0;
		patternAdvanceOffset = 0;
		lockedValid = false;
		prevPatternLock = false;
		prevShiftOn = false;
		prevShiftBars = 4;
		heldLength = computeEffectiveLength();
		heldSwing = computeEffectiveSwing();
		clearRatchetSchedule();
		timeSinceLastAdvance = 0.f;
		customSourceName = "Fresh custom pattern";
		// Force a clean editor resync so reset/default param values are never
		// interpreted as a user edit that could overwrite the custom pattern.
		lastBank = -1;
		lastPattern = -1;
		lastEditStep = -1;
		lastEditBar = -1;
		lastEditNote = -999;
		lastEditGate = -1;
		lastEditTie = -1;
		lastEditProb = -1.f;
		lastEditGhost = -1;
		lastEditRatchet = -1;
		lastEditCondition = -1;
		for (int i = 0; i < 16; i++) lastStepGateButtons[i] = 0;
		suppressStepButtonApply = false;
		syncEditorFromCustom();
	}

	void onRandomize(const Module::RandomizeEvent& e) override {
		// Pattern Lock blocks Rack Randomize entirely, as in MSQ and DSQ.
		// The new Shift controls also have randomization disabled at
		// config time (switches) or explicitly (Bars knob).
		if (isPatternLocked())
			return;
		Module::onRandomize(e);
	}
};

struct TropicRaineSourceDisplay : TransparentWidget {
	TropicRaine* module = nullptr;
	TropicRaineSourceDisplay() {
		box.size = Vec(220.f, 14.f);
	}
	void drawLayer(const DrawArgs& args, int layer) override {
		if (layer != 1) return;
		std::string text = "Source: Fresh custom pattern";
		if (module) text = "Source: " + module->customSourceName;
		if (text.size() > 44) text = text.substr(0, 41) + "...";
		std::shared_ptr<window::Font> font = APP->window ? APP->window->loadFont(asset::system("res/fonts/ShareTechMono-Regular.ttf")) : nullptr;
		if (font) nvgFontFaceId(args.vg, font->handle);
		nvgFontSize(args.vg, 9.f);
		nvgFillColor(args.vg, nvgRGBA(0x22, 0x22, 0x22, 0xff));
		nvgTextAlign(args.vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
		nvgText(args.vg, 0.f, box.size.y * 0.5f, text.c_str(), NULL);
	}
};

struct TropicRaineWidget : ModuleWidget {
	TropicRaineWidget(TropicRaine* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/TropicRaine.svg")));

		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		// Panel redesign (2026-12-12, Chunk 3): horizontal bands, creation order
		// matches panel-position (RackAccess) order. Transport inputs sit with
		// transport knobs; each CV row sits directly under its parent band;
		// the step editor block is contiguous above the step grid.

		// Transport band
		addParam(createParamCentered<CKSS>(Vec(18.f, 38.f), module, TropicRaine::CLOCK_SOURCE_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(Vec(60.f, 38.f), module, TropicRaine::BPM_PARAM));
		addParam(createParamCentered<VCVButton>(Vec(102.f, 38.f), module, TropicRaine::RUN_PARAM));
		addParam(createParamCentered<CKSS>(Vec(144.f, 38.f), module, TropicRaine::RUN_SOURCE_PARAM));
		addInput(createInputCentered<PJ301MPort>(Vec(18.f, 66.f), module, TropicRaine::CLOCK_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(60.f, 66.f), module, TropicRaine::RUN_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(102.f, 66.f), module, TropicRaine::RESET_INPUT));

		// Pattern band (knobs/switches, then their CV inputs)
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(18.f, 94.f), module, TropicRaine::PATTERN_BANK_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(60.f, 94.f), module, TropicRaine::PATTERN_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(102.f, 94.f), module, TropicRaine::LENGTH_PARAM));
		addParam(createParamCentered<CKSS>(Vec(144.f, 94.f), module, TropicRaine::PATTERN_LOCK_PARAM));
		addParam(createParamCentered<CKSS>(Vec(186.f, 94.f), module, TropicRaine::PATTERN_SHIFT_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(Vec(228.f, 94.f), module, TropicRaine::PATTERN_SHIFT_BARS_PARAM));
		addInput(createInputCentered<PJ301MPort>(Vec(18.f, 122.f), module, TropicRaine::PATTERN_BANK_CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(60.f, 122.f), module, TropicRaine::PATTERN_CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(102.f, 122.f), module, TropicRaine::LENGTH_CV_INPUT));

		// Pitch/Scale band (with octave range, then transpose/Fill CVs)
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(18.f, 150.f), module, TropicRaine::SCALE_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(60.f, 150.f), module, TropicRaine::ROOT_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(102.f, 150.f), module, TropicRaine::TRANSPOSE_SEMITONES_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(144.f, 150.f), module, TropicRaine::TRANSPOSE_OCTAVES_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(186.f, 150.f), module, TropicRaine::OCTAVE_LOW_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(228.f, 150.f), module, TropicRaine::OCTAVE_HIGH_PARAM));
		addInput(createInputCentered<PJ301MPort>(Vec(18.f, 178.f), module, TropicRaine::TRANSPOSE_SEMITONES_CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(60.f, 178.f), module, TropicRaine::TRANSPOSE_OCTAVES_CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(102.f, 178.f), module, TropicRaine::FILL_CV_INPUT));

		// Variation band (Global Probability CV ends the band)
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(18.f, 206.f), module, TropicRaine::VARIATION_MODE_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(Vec(60.f, 206.f), module, TropicRaine::VARIATION_AMOUNT_PARAM));
		addInput(createInputCentered<PJ301MPort>(Vec(102.f, 206.f), module, TropicRaine::VARIATION_AMOUNT_CV_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(Vec(144.f, 206.f), module, TropicRaine::SWING_PARAM));
		addInput(createInputCentered<PJ301MPort>(Vec(186.f, 206.f), module, TropicRaine::SWING_CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(228.f, 206.f), module, TropicRaine::PROBABILITY_CV_INPUT));

		// Step editor band (selectors and details, then triggers)
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(18.f, 234.f), module, TropicRaine::EDIT_BAR_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(60.f, 234.f), module, TropicRaine::EDIT_STEP_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(102.f, 234.f), module, TropicRaine::EDIT_NOTE_PARAM));
		addParam(createParamCentered<CKSS>(Vec(144.f, 234.f), module, TropicRaine::EDIT_GATE_PARAM));
		addParam(createParamCentered<CKSS>(Vec(186.f, 234.f), module, TropicRaine::EDIT_TIE_PARAM));
		addParam(createParamCentered<CKSS>(Vec(228.f, 234.f), module, TropicRaine::EDIT_STEP_GHOST_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(Vec(18.f, 262.f), module, TropicRaine::EDIT_PROBABILITY_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(60.f, 262.f), module, TropicRaine::EDIT_RATCHET_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(102.f, 262.f), module, TropicRaine::EDIT_CONDITION_PARAM));
		addInput(createInputCentered<PJ301MPort>(Vec(144.f, 262.f), module, TropicRaine::RATCHET_CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(186.f, 262.f), module, TropicRaine::RANDOMIZE_TRIGGER_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(228.f, 262.f), module, TropicRaine::PATTERN_ADVANCE_TRIGGER_INPUT));

		// Step grid (selected bar): two adjacent rows, nothing interposed
		for (int i = 0; i < 16; i++) {
			float x = 20.f + (i % 8) * 28.f;
			float y = 290.f + (i / 8) * 18.f;
			addParam(createParamCentered<CKSS>(Vec(x, y), module, TropicRaine::STEP_GATE_BUTTON_PARAM + i));
		}

		// Outputs
		addOutput(createOutputCentered<PJ301MPort>(Vec(18.f, 336.f), module, TropicRaine::PITCH_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(60.f, 336.f), module, TropicRaine::GATE_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(102.f, 336.f), module, TropicRaine::CLOCK_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(144.f, 336.f), module, TropicRaine::RESET_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(186.f, 336.f), module, TropicRaine::END_OF_PATTERN_OUTPUT));

		TropicRaineSourceDisplay* sourceDisplay = createWidget<TropicRaineSourceDisplay>(Vec(10.f, 362.f));
		sourceDisplay->module = module;
		addChild(sourceDisplay);
	}

	void appendContextMenu(Menu* menu) override {
		TropicRaine* m = dynamic_cast<TropicRaine*>(module);
		if (!m) return;
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("Custom pattern source: " + m->customSourceName));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuItem("Undo last pattern edit (one level)", "", [=]() {
			m->restoreUndoPatternSnapshot();
		}));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuItem("Copy current pattern to custom (editable)", "", [=]() {
			if (m->isPatternLocked()) return;
			m->saveUndoPatternSnapshot();
			int bank = m->bankIndex();
			int pat = m->patternIndex(bank);
			m->customSourceName = m->sourceLabelForBankPattern(bank, pat);
			for (int i = 0; i < TropicRaine::MAX_STEPS; i++) {
				m->customPattern.step[i] = m->getBaseStep(bank, pat, i);
			}
			m->params[TropicRaine::PATTERN_BANK_PARAM].setValue(3.f);
			m->params[TropicRaine::PATTERN_PARAM].setValue(0.f);
			m->syncEditorFromCustom();
		}));
		menu->addChild(createMenuItem("Clear all custom pattern steps", "", [=]() {
			if (m->isPatternLocked()) return;
			m->saveUndoPatternSnapshot();
			m->customSourceName = "Fresh custom pattern";
			for (int i = 0; i < TropicRaine::MAX_STEPS; i++) {
				m->customPattern.step[i].note = 60;
				m->customPattern.step[i].gate = false;
				m->customPattern.step[i].tie = false;
				m->customPattern.step[i].probability = 1.f;
				m->customPattern.step[i].ghost = false;
				m->customPattern.step[i].ratchet = 1;
				m->customPattern.step[i].condition = 0;
			}
			m->params[TropicRaine::PATTERN_BANK_PARAM].setValue(3.f);
			m->params[TropicRaine::PATTERN_PARAM].setValue(0.f);
			m->syncEditorFromCustom();
		}));
		menu->addChild(createMenuItem("Randomize custom melody (25% gates)", "", [=]() {
			m->randomizeCustomMelody();
		}));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("Bar/step editing (custom pattern)"));
		menu->addChild(createMenuItem("Copy selected bar", "", [=]() {
			int bank = m->bankIndex();
			int pat = m->patternIndex(bank);
			int start = m->editBarIndex() * 16;
			for (int i = 0; i < 16; i++) m->barClipboard.step[i] = m->getBaseStep(bank, pat, start + i);
			m->hasBarClipboard = true;
		}));
		menu->addChild(createMenuItem("Cut selected bar", "", [=]() {
			if (m->isPatternLocked()) return;
			m->saveUndoPatternSnapshot();
			int start = m->editBarIndex() * 16;
			for (int i = 0; i < 16; i++) { m->barClipboard.step[i] = m->customPattern.step[start + i]; m->customPattern.step[start + i] = TropicRaine::StepData(); m->customPattern.step[start + i].note = 60; m->customPattern.step[start + i].probability = 1.f; }
			m->hasBarClipboard = true;
			m->params[TropicRaine::PATTERN_BANK_PARAM].setValue(3.f); m->params[TropicRaine::PATTERN_PARAM].setValue(0.f); m->syncEditorFromCustom();
		}));
		menu->addChild(createMenuItem("Paste bar to selected bar", "", [=]() {
			if (m->isPatternLocked()) return;
			m->saveUndoPatternSnapshot();
			if (!m->hasBarClipboard) return;
			int start = m->editBarIndex() * 16;
			for (int i = 0; i < 16; i++) m->customPattern.step[start + i] = m->barClipboard.step[i];
			m->params[TropicRaine::PATTERN_BANK_PARAM].setValue(3.f); m->params[TropicRaine::PATTERN_PARAM].setValue(0.f); m->syncEditorFromCustom();
		}));
		menu->addChild(createMenuItem("Clear selected bar", "", [=]() {
			if (m->isPatternLocked()) return;
			m->saveUndoPatternSnapshot();
			int start = m->editBarIndex() * 16;
			for (int i = 0; i < 16; i++) { m->customPattern.step[start + i] = TropicRaine::StepData(); m->customPattern.step[start + i].note = 60; m->customPattern.step[start + i].probability = 1.f; }
			m->params[TropicRaine::PATTERN_BANK_PARAM].setValue(3.f); m->params[TropicRaine::PATTERN_PARAM].setValue(0.f); m->syncEditorFromCustom();
		}));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuItem("Copy selected step", "", [=]() { int s = m->editStepIndex(); m->stepClipboard = m->getBaseStep(m->bankIndex(), m->patternIndex(m->bankIndex()), s); m->hasStepClipboard = true; }));
		menu->addChild(createMenuItem("Cut selected step", "", [=]() {
			if (m->isPatternLocked()) return;
			m->saveUndoPatternSnapshot(); int s = m->editStepIndex(); m->stepClipboard = m->customPattern.step[s]; m->hasStepClipboard = true; m->customPattern.step[s] = TropicRaine::StepData(); m->customPattern.step[s].note=60; m->customPattern.step[s].probability=1.f; m->params[TropicRaine::PATTERN_BANK_PARAM].setValue(3.f); m->params[TropicRaine::PATTERN_PARAM].setValue(0.f); m->syncEditorFromCustom(); }));
		menu->addChild(createMenuItem("Paste step to selected step", "", [=]() {
			if (m->isPatternLocked()) return;
			m->saveUndoPatternSnapshot(); if (!m->hasStepClipboard) return; int s = m->editStepIndex(); m->customPattern.step[s] = m->stepClipboard; m->params[TropicRaine::PATTERN_BANK_PARAM].setValue(3.f); m->params[TropicRaine::PATTERN_PARAM].setValue(0.f); m->syncEditorFromCustom(); }));
		menu->addChild(createMenuItem("Clear selected step", "", [=]() {
			if (m->isPatternLocked()) return;
			m->saveUndoPatternSnapshot(); int s = m->editStepIndex(); m->customPattern.step[s] = TropicRaine::StepData(); m->customPattern.step[s].note=60; m->customPattern.step[s].probability=1.f; m->params[TropicRaine::PATTERN_BANK_PARAM].setValue(3.f); m->params[TropicRaine::PATTERN_PARAM].setValue(0.f); m->syncEditorFromCustom(); }));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuItem("Reset playback position", "", [=]() {
			m->resetPatternState();
		}));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuItem("Export module config JSON...", "", [=]() {
			json_t* rootJ = m->dataToJson();
			if (!rootJ) return;
			char* path = osdialog_file(OSDIALOG_SAVE, NULL, "tropic-raine-config.json", NULL);
			if (path) {
				FILE* f = std::fopen(path, "w");
				if (f) { json_dumpf(rootJ, f, JSON_INDENT(2)); std::fclose(f); }
				free(path);
			}
			json_decref(rootJ);
		}));
		menu->addChild(createMenuItem("Import module config JSON...", "", [=]() {
			if (m->isPatternLocked()) return;
			char* path = osdialog_file(OSDIALOG_OPEN, NULL, NULL, NULL);
			if (path) {
				json_error_t err;
				json_t* rootJ = json_load_file(path, 0, &err);
				if (rootJ) {
					m->dataFromJson(rootJ);
					json_decref(rootJ);
				}
				free(path);
			}
		}));
	}
};

Model* modelTropicRaine = createModel<TropicRaine, TropicRaineWidget>("TropicRaine");
