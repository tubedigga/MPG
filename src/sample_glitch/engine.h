// SPDX-License-Identifier: AGPL-3.0-only
// Shared Sample Glitch engine state (service / MIDI / audio / screen).
#pragma once
#include "sample_glitch/card_roots.h"
#include "sample_glitch/pad_cell.h"
#include "sample_glitch/send_bus.h"
#include <array>
#include <atomic>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace sg {

// Stock Shift+/- undo/redo. Manual names Undo/Redo but states no depth limit → 32.
constexpr unsigned k_undo_depth = 32;

struct UndoPadState {
    unsigned length = 32;
    unsigned loop_start = 0;
    unsigned loop_end = 15;
    std::array<SeqStep, k_max_steps> steps {};
    VoiceParams voice {};
    std::array<float, k_max_chops> chops {};
    std::array<int8_t, k_max_chops> chop_pad {{
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1}};
    unsigned chop_count = 0;
    int chop_selected = -1;
    float level = 1.f;
    bool sample_note_on = false;
    // Full pad restore (Ash): sample + FX + launch, not just seq/voice.
    std::shared_ptr<const LoadedSample> sample {};
    std::string library_path;
    bool ram_edited = false;
    LaunchMode launch_mode = LaunchMode::Toggle;
    std::array<InsertSlot, k_insert_slots> inserts {};
    uint8_t fx_slot = 0;
    int fx_catalog = 1;
};

struct UndoFrame {
    std::array<UndoPadState, k_num_pads> pads {};
    int focused = 0;
    uint8_t lock_param = 0;
    std::array<char, 40> label {{'e','d','i','t','\0'}}; // shown in Undo/Redo toast
};

enum class LoadRequestKind : uint8_t { None, File, Demo, Preview };

// Save never writes until a name is committed (stock Project → Save).
enum class SavePrompt : uint8_t { None = 0, Name = 1, Overwrite = 2 };
enum class SaveChoice : uint8_t { Overwrite = 0, SaveAs = 1 };
constexpr unsigned k_project_name_max = 16;

struct LoadRequest {
    LoadRequestKind kind = LoadRequestKind::None;
    int pad = 0;
    std::string path; // or demo kind
};

class Engine {
public:
    Engine();

    MasterClock clock;
    std::array<PadCell, k_num_pads> pads {};
    // Shared Mix sends. [0] = Mix K2 (default Delay), [1] = Mix K3 (default Reverb).
    // One FX each, summed across pads — not a chain per pad.
    std::array<SendBus, k_send_count> sends {};
    std::atomic<int> focused {0};
    // Ash final UX: SAMPLE + SEQ are primary; page follows mode/sub/overlays.
    std::atomic<uint8_t> primary {uint8_t(PrimaryMode::Sample)};
    std::atomic<uint8_t> sample_sub {uint8_t(SampleSub::Trim)};
    std::atomic<uint8_t> seq_sub {uint8_t(SeqSub::Grid)};
    // Stock SAMPLE soft columns: each Bi cycles its own page independently.
    // Indices: B1 0..3 (Trim/Mix/Send/Amp), B2 0 (Tune only), B3 0..1 (Filter/FiltEnv).
    std::atomic<uint8_t> soft_col0 {0};
    std::atomic<uint8_t> soft_col1 {0};
    std::atomic<uint8_t> soft_col2 {0};
    std::atomic<uint8_t> soft_active_col {0}; // last pressed soft column 0..2
    std::atomic<bool> loop_lock {false}; // Shift+B1 stock Loop Lock
    // Deprecated: old forever-footer bank flip. Kept for binary compat / ignored.
    std::atomic<uint8_t> sample_soft_bank {0};
    std::atomic<uint8_t> page {uint8_t(PadPage::Trim)};
    std::atomic<uint8_t> main_volume {100};
    std::atomic<bool> shift {false};
    // Tap Tempo latches a mid-screen BPM overlay in any mode (press again = dismiss).
    std::atomic<bool> tempo_overlay {false};
    // Shift+Tap Tempo toggles stock-style metronome click (Ash).
    std::atomic<bool> metronome {false};
    // Wheel-press arms this step for per-step param locks (-1 = pad defaults).
    std::atomic<int> lock_step {-1};
    // RECORD latch (press on/off): knob automation + SEQ live note write.
    // Never stops clips; never SAMPLE↔SEQ flip. SEQ pads do not launch while on;
    // SAMPLE pads still trigger the sample.
    std::atomic<bool> auto_record {false};
    // Erase+knob prompt pending (-1 = none). Cleared notice uses flash_confirm toast.
    std::atomic<int> erase_auto_param {-1};
    // Legacy top-banner atomics — kept cleared; toast is confirm_text / confirm_ns.
    std::atomic<int> auto_cleared_banner {-1};
    std::atomic<uint64_t> auto_cleared_ns {0};
    // SEQ Shift+K1 selects AutoParam; Shift+K2 writes value on hover step (Ash).
    // Shift+/- is stock undo/redo — never cycles lock params.
    std::atomic<uint8_t> lock_param {uint8_t(AutoStart)};
    // Soft B1–B3: lock shapes over brace (not Brace/Zoom/Lock tools).
    std::atomic<uint8_t> lock_shape {uint8_t(LockShape::RampUp)};
    std::atomic<uint8_t> lock_shape_res {1}; // B2 ×2 / B3 ÷2 (min 1)
    // Advances on each Random shape apply so re-select / ×2 / ÷2 get a new pattern.
    std::atomic<uint32_t> lock_rand_seed {1};
    // Soft tool restored when Shift released (Ash: back to brace / note scroll).
    std::atomic<uint8_t> seq_sub_before_shift {uint8_t(SeqSub::Brace)};
    // Per-pad peak for Mix VU (0..1), updated on audio thread.
    std::array<std::atomic<float>, k_num_pads> pad_peak {};

    // Browser (service + MIDI + screen). Guard with browser_lock for vectors.
    // Sample Select root = SD "Sample Library" (nested folders OK).
    std::mutex browser_lock;
    CardDiscovery card {};
    std::string browser_root;   // Sample Library (or fallback); browser_up cannot leave this
    std::string browser_folder;
    std::vector<BrowserEntry> browser_entries;
    std::atomic<int> browser_cursor {0};
    std::atomic<bool> browser_dirty {true};
    // Soft B1 Back restores prior SAMPLE/SEQ screen when at Sample Library root.
    std::atomic<uint8_t> browser_return_primary {uint8_t(PrimaryMode::Sample)};
    std::atomic<uint8_t> browser_return_page {uint8_t(PadPage::Trim)};
    std::atomic<uint8_t> browser_return_sample_sub {uint8_t(SampleSub::Trim)};
    std::atomic<float> preview_volume {0.85f}; // browser right knob (K3)
    // Mid-screen assign flash: name + "assign to pad N" after wheel-click load.
    std::atomic<int> assign_banner_pad {0}; // 1-based pad; 0 = idle
    std::atomic<uint64_t> assign_banner_ns {0};
    std::array<char, 48> assign_banner_name {{}};
    // Shift+pad commit confirm: half-size tempo-style toast, ~1.5s (Ash).
    std::atomic<uint64_t> confirm_ns {0};
    std::array<char, 48> confirm_text {{}};

    // Load queue: MIDI asks, service fulfills, audio swaps shared_ptr.
    std::mutex load_lock;
    LoadRequest pending_load {};
    std::array<std::shared_ptr<const LoadedSample>, k_num_pads> live_samples {};

    PadCell& pad(int i) { return pads[size_t(std::clamp(i, 0, int(k_num_pads) - 1))]; }
    PadCell& focus() { return pad(focused.load()); }

    void refresh_card();
    void open_browser();
    void browser_back(); // Soft B1 — up one folder; exit only at library root
    void browser_up();
    void browser_move(int delta); // scroll + wheel preview of focused file
    void browser_activate(); // wheel click: enter folder / .. OR load WAV onto pad
    void set_preview_volume(float v01); // browser K3 — live gain, no Shift+wheel
    void nudge_preview_volume(float delta01); // kept for tests / absolute deltas
    void flash_assign_banner(std::string_view name, int pad0);
    void flash_confirm(std::string_view text); // short mid-screen confirm after commits
    // Shift+Erase latches copy; release Shift; next pad pastes (no launch/Shift+pad).
    // SAMPLE → sample only; SEQ → sequence only. Never both.
    enum class CopyKind : uint8_t { None = 0, Sample = 1, Sequence = 2 };
    std::atomic<uint8_t> copy_kind {uint8_t(CopyKind::None)};
    std::atomic<int> copy_source_pad {-1};
    void arm_copy();                 // Shift+Erase — prompt + latch from focused pad
    void cancel_copy();
    bool copy_armed() const { return CopyKind(copy_kind.load()) != CopyKind::None; }
    bool paste_copy_to(int dest_pad); // next pad while latched (beats launch/Shift+pad)
    void queue_load_file(int pad, const std::string& path);
    void queue_preview_file(int pad, const std::string& path);
    // Explicit load-demo / host tool only — boot and New Project stay blank.
    void queue_demo_if_empty();
    bool service_loads(); // service thread: perform pending load; true if work done
    void maybe_preview_cursor(); // queue preview for current browser file row

    // Stock SAMPLE SELECT / SAVE SAMPLE / PROJECT (manual v1.4.0). Service-thread OK.
    void enter_project_page(); // Shift+Pad16 only — Pad FX stays unassigned
    bool save_focused_sample(); // Shift+Sample Select
    // Opens the name keyboard or Overwrite / Save As. Never writes a file.
    bool save_project();
    void begin_save();
    void save_wheel(int delta);     // name: letter/number; overwrite: left/right
    void save_click();              // name: enter glyph; overwrite: commit choice
    void save_move_char(int delta); // −/+ moves onto a character already in the name
    void save_erase_char();         // back: delete the last character
    void save_clear_name();         // Shift+back: wipe the name
    bool save_commit();             // Do It — write the named project
    void save_cancel();
    SavePrompt save_prompt() const { return save_prompt_; }
    SaveChoice save_choice() const { return save_choice_; }
    const std::string& save_name() const { return save_edit_; }
    unsigned save_cursor() const { return save_cursor_; }
    char save_glyph() const;
    // `width` characters centered on the highlighted glyph. `highlight` is its index.
    void save_glyph_window(char* out, int width, int& highlight) const;
    bool project_saved() const { return project_saved_; }
    const std::string& project_name() const { return project_name_; }
    bool load_project();
    void new_project(); // blank pads: no notes, no samples, fresh defaults

    // Audio
    void audio_opened(unsigned rate);
    void render(float* interleaved_stereo, unsigned frames);
    // Transport: Stop keeps launch arm (clip_want_on); Play resumes armed pads (Ash).
    void start_clock();
    void stop_clock();

    // Pad launch from MIDI
    void pad_press(int pad, float velocity);           // SEQ: clip launch only
    void pad_press_sample(int pad, float velocity);    // SAMPLE: one-shot / note-on (never clip)
    void pad_release(int pad);
    // Hold Mute + pad: quantized audio mute/unmute (sequence keeps running).
    void toggle_pad_audio_mute(int pad);
    void request_pad_audio_mute(int pad, bool muted);
    void mute_all_pads(); // Mute held + soft B2 — performance cut
    void apply_due_mutes(); // audio thread
    void apply_due_launches();
    // Focus only — hold SAMPLE + pad (no trigger) or hold SEQ + pad (no launch/stop).
    void select_pad(int pad);
    void toggle_sample_note_on(); // Shift+Chop — pad gate / seq step gate; flash_confirm toast

    // Sequencer note entry helper (cursor step — wheel path / tests).
    void seq_pad_note_entry(int pad, float velocity);
    // Record+pad: write note at that pad's playhead; never stop/launch clips (Ash).
    void live_record_pad_note(int pad, float velocity);

    // Transport / edit helpers
    void half_length();
    void double_length(); // Shift+DOUBLE: duplicate brace contents, push later steps
    void trim_seq_to_brace(); // Shift+SEQ secondary Trim: delete outside brace
    void half_speed();   // Shift+Pad6 → focused clip
    void double_speed(); // Shift+Pad7 → focused clip
    void cycle_launch_mode(int pad);
    // Sample playback loop (OneShot→Forward→PingPong). Loop point = return when looping.
    void cycle_sample_loop(int pad);
    // SAMPLE Shift+Loop — stock reverse toggle (SEQ Shift+Loop stays brace jump).
    void toggle_sample_reverse(int pad);

    // Primary SAMPLE / SEQ modes — never stop clips.
    void enter_sample_mode();
    void enter_seq_mode();
    void set_sample_sub(SampleSub sub);
    void set_seq_sub(SeqSub sub);
    void flip_sample_soft_bank(); // no-op legacy; SAMPLE re-press just re-enters
    void apply_sample_soft(unsigned soft_index); // B1=0 B2=1 B3=2 cycle column
    void apply_sample_shift_soft(unsigned soft_index); // Shift+B1 Loop Lock · B2 normalize
    // Trim region ops (Ash): normalize peak between start/end; trim RAM to start–end.
    void normalize_trim_region();
    void trim_sample_to_region(); // Shift+Pad13 — library original untouched
    void apply_seq_soft(unsigned soft_index); // B1 shape · B2 ×2 · B3 ÷2 over brace
    void apply_seq_shift_soft(unsigned soft_index); // same as soft (Trim dropped)
    void cycle_lock_shape();                 // B1
    void double_lock_shape_res();            // B2
    void half_lock_shape_res();              // B3
    void apply_lock_shape_to_brace();        // write current shape × res onto lock_param
    LockShape current_lock_shape() const { return LockShape(lock_shape.load()); }
    SampleSub soft_column_current(unsigned soft_index) const;
    void sync_page_from_soft_columns();

    void enter_trim_page();
    void enter_pitch_page();
    void enter_chop_page();
    // Chop overlay: equal 2..16 + lazy pad assign. Pads play/select slices only
    // while Chop is active; leaving returns to the single sample for the track.
    bool in_chop_mode() const {
        return SampleSub(sample_sub.load()) == SampleSub::Chop;
    }
    void chop_pad_press(int pad_index);
    void equal_chop_split(unsigned n);
    // Chop-page K1/K2: edit selected slice start/end (not whole-sample trim).
    void set_chop_edge(bool edit_end, float pos01);
    // Chop mode Erase+pad: delete that pad's chop marker only (sample stays).
    void erase_chop_for_pad(int pad_index);
    // Soft B3 in Chop: clear all chop markers on the focused pad (sample stays).
    void clear_all_chops();
    // Soft B1/B2 in Chop: equal-split ladder 2↔4↔8↔16.
    void chop_equal_double();
    void chop_equal_halve();
    void enter_envs_page();
    void enter_filter_page();
    void enter_pad_fx_page(); // Pad FX button — insert editor (toggle)
    // Hold Pad FX + pad: focus that pad's inserts. No launch, stop, or retrigger.
    // Stays on Pad FX and keeps the current slots / params / mixer view.
    void select_pad_fx(int pad);
    void set_pad_fx_view(PadFxView v);
    void nudge_pad_fx_catalog(int delta);
    void assign_pad_fx_from_catalog(); // wheel click on Slots view
    void reorder_pad_fx_slot(int direction); // ±
    void arm_lock_step_at_cursor();
    void toggle_step_at_cursor(); // wheel press ONLY: add/toggle note at hover
    // SEQ data-wheel click. Toggles the note at the hover step whether or not
    // Shift is held (Ash): drop a note, then set its lock without releasing Shift.
    // Shift+wheel scroll and Shift+K1/K2/K3 are separate paths.
    void seq_wheel_click(bool shift_held);
    void clear_focused_lane();    // Erase+Seq: clear all notes on focused pad lane
    // Erase+pad in SEQ: clear that pad's sequence notes only (sample/params untouched).
    void clear_pad_lane(int pad);
    // Erase+pad in SAMPLE: clear that pad's sample assignment only (sequence stays).
    void clear_pad_sample(int pad);
    void toggle_auto_record();    // RECORD arm — never stops clips / never flips SAMPLE/SEQ
    void record_auto(AutoParam param, float value); // write to playhead step if recording
    void request_erase_auto(AutoParam param);       // Erase+knob → clear + flash_confirm toast
    void confirm_erase_auto();                      // B2 yes (if prompt path used)
    void cancel_erase_auto();                       // B3 no
    void clear_auto_param(int pad, AutoParam param); // wipe that param across lane
    void apply_playhead_automation(PadCell& p);      // live-push locks without retrigger
    // Knob / sound-design live push: merges playhead locks when the clip is
    // running so edits never strip automation or snap the playhead (Ash).
    void live_push_pad(int pad_index);
    void live_push_focus() { live_push_pad(focused.load()); }
    void cycle_lock_param(int direction);            // Shift+K1 discrete / tests
    void set_lock_param_from_knob(float t01);        // SEQ Shift+K1 — pick lock param
    void set_lock_value_from_unit(float t01);        // SEQ Shift+K2 — write hover step value
    void nudge_lock_param_value(int wheel_delta);    // tests / legacy nudge
    void begin_seq_shift_locks();                    // Shift down in SEQ → Lock tool + arm step
    void end_seq_shift_locks();                      // Shift up → brace; leave accidental browser
    AutoParam current_lock_param() const;
    // Stock Shift+− / Shift++ undo & redo (incl. SEQ). Bounded stack = k_undo_depth.
    // label appears in the 1–2s Undo/Redo info box (Ash).
    void push_undo(const char* label = "edit");
    // Coalesce continuous knob / automation gestures into one frame.
    void ensure_undo_point(const char* label = "edit");
    void break_undo_coalesce();
    bool undo();
    bool redo();
    unsigned undo_depth() const { return unsigned(undo_stack_.size()); }
    unsigned redo_depth() const { return unsigned(redo_stack_.size()); }
    // Copy/paste + multi-select deferred (Ash).
    // 0 start, 1 end, 2 pitch, 3 amp_loop_ms, 4 filter_base, 5 filter_loop_ms
    void nudge_edit(int which, float delta);
    void move_seq_cursor(int delta);
    void set_seq_cursor(int index);
    void clamp_seq_cursor();
    int seq_cursor_clamped() const;
    void set_loop_brace_start(unsigned step);
    void set_loop_brace_end(unsigned step);
    // Elektron-style rotate inside brace (SEQ Shift+K3). Brace bounds fixed.
    void rotate_brace(int delta); // +1 = left (earlier), −1 = right
    void rotate_brace_cursor_to_start(); // hover step → brace start
    void nudge_seq_zoom(int direction); // -1 zoom in (fewer visible), +1 zoom out
    void set_seq_zoom_from_knob(float t01);
    void follow_seq_view(); // keep cursor visible in zoom window
    // SEQ Shift+Loop: jump zoom window onto brace start–end (Ash). Sample Loop unchanged.
    void reveal_seq_brace();
    int seq_zoom_clamped() const;
    int seq_view_clamped() const;
    void set_status(std::string_view text);
    std::string status_text() const;
    void toggle_tempo_overlay(); // Tap Tempo button
    void toggle_metronome(); // Shift+Tap Tempo — Metro on/off confirm + audible click
    void nudge_tempo_from_wheel(int delta, bool fine); // overlay: wheel / Shift+wheel
    bool in_sample_mode() const { return PrimaryMode(primary.load()) == PrimaryMode::Sample; }
    bool in_seq_mode() const { return PrimaryMode(primary.load()) == PrimaryMode::Seq; }
    bool is_overlay_page() const {
        auto p = PadPage(page.load());
        return p == PadPage::Browser || p == PadPage::Global || p == PadPage::Project
            || p == PadPage::PadFx;
    }
    // Restore SAMPLE soft page after closing Pad FX overlay.
    std::atomic<uint8_t> pad_fx_return_sample_sub {uint8_t(SampleSub::Trim)};
    std::atomic<uint8_t> pad_fx_return_primary {uint8_t(PrimaryMode::Sample)};
    // Switch to Seq WITHOUT stopping clips/transport.
    void enter_sequencer_page();

    // MIDI + draw share this without locks — aligned atomic only.
    std::atomic<int> seq_cursor {0};
    // Seq zoom window: how many steps drawn + scroll origin (Ash denser editing).
    std::atomic<int> seq_zoom {16};
    std::atomic<int> seq_view {0};

private:
    void inject_browser_parent_row(); // ".." when below Samples/ (holds browser_lock)
    UndoFrame capture_undo_frame() const;
    void apply_undo_frame(const UndoFrame& frame);
    bool write_project_file();
    void open_name_prompt(const std::string& prefill);
    void snap_save_glyph(char c);
    SavePrompt save_prompt_ = SavePrompt::None;
    SaveChoice save_choice_ = SaveChoice::Overwrite;
    std::string project_name_;
    bool project_saved_ = false;
    std::string save_edit_;
    unsigned save_cursor_ = 0;
    int save_glyph_index_ = 0;
    // Lock-free double-buffer status: MIDI is SCHED_FIFO; never block it on a mutex
    // held by the screen thread (priority-inversion / watchdog reboot candidate).
    std::atomic<unsigned> status_epoch_ {0};
    std::array<char, 96> status_buf0_ {{'S','a','m','p','l','e',' ','G','l','i','t','c','h','\0'}};
    std::array<char, 96> status_buf1_ {{}};
    std::deque<UndoFrame> undo_stack_ {};
    std::deque<UndoFrame> redo_stack_ {};
    bool undo_coalesce_ = false;
    bool undo_suppress_ = false; // true while applying undo/redo
    // Metronome click envelope (audio thread only).
    int metro_click_i_ = -1;
    float metro_click_freq_ = 1400.f;
    float metro_click_amp_ = 0.28f;
    int64_t metro_last_beat_ = -1;
};

// Hold Pad FX + pad. Mirrors hold SAMPLE / hold SEQ (select, don't trigger),
// but the button is also a short-press toggle, so a close waits until release.
// A pad tap during the hold cancels that close and stays on the new pad's FX.
struct PadFxHoldGesture {
    bool held = false;
    bool close_on_release = false;
};

// Returns true when the caller should run the short-press toggle (enter_pad_fx_page).
// Opening still happens on the press. Closing happens on release, and only if no
// pad was chosen and the editor is still up — so the hold can pick a pad first.
inline bool pad_fx_button_edge(PadFxHoldGesture& g, bool on_pad_fx_page, bool pressed) {
    g.held = pressed;
    if (!pressed) {
        const bool toggle = g.close_on_release && on_pad_fx_page;
        g.close_on_release = false;
        return toggle;
    }
    if (on_pad_fx_page) {
        g.close_on_release = true;
        return false;
    }
    g.close_on_release = false;
    return true;
}

// Pad tap consumed the hold: stay on Pad FX after release.
inline void pad_fx_hold_consumed_pad(PadFxHoldGesture& g) {
    g.close_on_release = false;
}

// True for every Bank A pad while Pad FX is held. The surface checks this
// before Shift+pad shortcuts, so the tap does not half/double or launch.
inline bool pad_fx_hold_selects(const PadFxHoldGesture& g, int pad) {
    return g.held && pad >= 0 && pad < int(k_num_pads);
}

// Bare pad-press destination after Mute / Erase / copy / hold-Pad-FX / Shift /
// Chop handlers. Only SEQ (no overlay) toggles clips. Pad FX = live one-shots.
// Browser / Global / Project leave sequences alone (Ash).
enum class PadPressAction : uint8_t {
    SampleOneShot, // pad_press_sample — SAMPLE + Pad FX
    SeqToggle,     // pad_press — SEQ clip launch/stop only
    None,          // overlays other than Pad FX
};

inline PadPressAction pad_press_action(PadPage page, PrimaryMode primary) {
    if (page == PadPage::PadFx)
        return PadPressAction::SampleOneShot;
    if (page == PadPage::Browser || page == PadPage::Global || page == PadPage::Project)
        return PadPressAction::None;
    if (primary == PrimaryMode::Seq)
        return PadPressAction::SeqToggle;
    return PadPressAction::SampleOneShot;
}

} // namespace sg
