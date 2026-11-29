#include "PlaybackSystem.hpp"
#include "MIDIConnect.hpp"
#include "InputHeader.h"
#include "timer.h" 
#include <cmath>
#include <algorithm>
#include <future>
#include <thread>
#include <condition_variable>
#include <iostream>
#include <fstream>
#include <filesystem>
#include <unordered_set>
#include <cctype>

#pragma comment(lib, "avrt.lib")

// Local mutex for input operations.
static std::mutex s_inputMutex;

// Windows version query typedef.
typedef LONG(WINAPI* RtlGetVersionPtr)(PRTL_OSVERSIONINFOW);

//----------------------------------------------------------------
// Global definitions.
HANDLE VirtualPianoPlayer::command_event = nullptr;
HANDLE VirtualPianoPlayer::waitable_timer = nullptr;
double g_totalSongSeconds = 0.0;
std::atomic<unsigned long long> g_panicSerial{ 0 };


struct KeySequence {
    std::vector<INPUT> events_press;
    std::vector<INPUT> events_release;
};
static std::unordered_map<std::string, KeySequence> g_keyCache;
const std::array<WORD, 256> VirtualPianoPlayer::SCAN_TABLE_AUTO = []() {
    std::array<WORD, 256> table{};
    table.fill(0);
    // Numbers
    table[static_cast<unsigned char>('1')] = 0x02;
    table[static_cast<unsigned char>('2')] = 0x03;
    table[static_cast<unsigned char>('3')] = 0x04;
    table[static_cast<unsigned char>('4')] = 0x05;
    table[static_cast<unsigned char>('5')] = 0x06;
    table[static_cast<unsigned char>('6')] = 0x07;
    table[static_cast<unsigned char>('7')] = 0x08;
    table[static_cast<unsigned char>('8')] = 0x09;
    table[static_cast<unsigned char>('9')] = 0x0A;
    table[static_cast<unsigned char>('0')] = 0x0B;
    // Lowercase letters
    table[static_cast<unsigned char>('q')] = 0x10;
    table[static_cast<unsigned char>('w')] = 0x11;
    table[static_cast<unsigned char>('e')] = 0x12;
    table[static_cast<unsigned char>('r')] = 0x13;
    table[static_cast<unsigned char>('t')] = 0x14;
    table[static_cast<unsigned char>('y')] = 0x15;
    table[static_cast<unsigned char>('u')] = 0x16;
    table[static_cast<unsigned char>('i')] = 0x17;
    table[static_cast<unsigned char>('o')] = 0x18;
    table[static_cast<unsigned char>('p')] = 0x19;
    table[static_cast<unsigned char>('a')] = 0x1E;
    table[static_cast<unsigned char>('s')] = 0x1F;
    table[static_cast<unsigned char>('d')] = 0x20;
    table[static_cast<unsigned char>('f')] = 0x21;
    table[static_cast<unsigned char>('g')] = 0x22;
    table[static_cast<unsigned char>('h')] = 0x23;
    table[static_cast<unsigned char>('j')] = 0x24;
    table[static_cast<unsigned char>('k')] = 0x25;
    table[static_cast<unsigned char>('l')] = 0x26;
    table[static_cast<unsigned char>('z')] = 0x2C;
    table[static_cast<unsigned char>('x')] = 0x2D;
    table[static_cast<unsigned char>('c')] = 0x2E;
    table[static_cast<unsigned char>('v')] = 0x2F;
    table[static_cast<unsigned char>('b')] = 0x30;
    table[static_cast<unsigned char>('n')] = 0x31;
    table[static_cast<unsigned char>('m')] = 0x32;
    // Punctuation (shifted numbers)
    table[static_cast<unsigned char>('!')] = 0x02;
    table[static_cast<unsigned char>('@')] = 0x03;
    table[static_cast<unsigned char>('#')] = 0x04;
    table[static_cast<unsigned char>('$')] = 0x05;
    table[static_cast<unsigned char>('%')] = 0x06;
    table[static_cast<unsigned char>('^')] = 0x07;
    table[static_cast<unsigned char>('&')] = 0x08;
    table[static_cast<unsigned char>('*')] = 0x09;
    table[static_cast<unsigned char>('(')] = 0x0A;
    table[static_cast<unsigned char>(')')] = 0x0B;
    // Uppercase letters (map same as lowercase)
    table[static_cast<unsigned char>('Q')] = 0x10;
    table[static_cast<unsigned char>('W')] = 0x11;
    table[static_cast<unsigned char>('E')] = 0x12;
    table[static_cast<unsigned char>('R')] = 0x13;
    table[static_cast<unsigned char>('T')] = 0x14;
    table[static_cast<unsigned char>('Y')] = 0x15;
    table[static_cast<unsigned char>('U')] = 0x16;
    table[static_cast<unsigned char>('I')] = 0x17;
    table[static_cast<unsigned char>('O')] = 0x18;
    table[static_cast<unsigned char>('P')] = 0x19;
    table[static_cast<unsigned char>('A')] = 0x1E;
    table[static_cast<unsigned char>('S')] = 0x1F;
    table[static_cast<unsigned char>('D')] = 0x20;
    table[static_cast<unsigned char>('F')] = 0x21;
    table[static_cast<unsigned char>('G')] = 0x22;
    table[static_cast<unsigned char>('H')] = 0x23;
    table[static_cast<unsigned char>('J')] = 0x24;
    table[static_cast<unsigned char>('K')] = 0x25;
    table[static_cast<unsigned char>('L')] = 0x26;
    table[static_cast<unsigned char>('Z')] = 0x2C;
    table[static_cast<unsigned char>('X')] = 0x2D;
    table[static_cast<unsigned char>('C')] = 0x2E;
    table[static_cast<unsigned char>('V')] = 0x2F;
    table[static_cast<unsigned char>('B')] = 0x30;
    table[static_cast<unsigned char>('N')] = 0x31;
    table[static_cast<unsigned char>('M')] = 0x32;
    return table;
    }();

std::pair<std::map<std::string, std::string>, std::map<std::string, std::string>>
VirtualPianoPlayer::define_key_mappings() {
    auto& cfg = midi::Config::getInstance();
    return { cfg.key_mappings["LIMITED"], cfg.key_mappings["FULL"] };
}
// ------------------------------
// KeySequence precomputation helper
// ------------------------------
static KeySequence computeKeySequence(const std::string& key) {
    KeySequence seq;
    // Detect modifiers
    bool hasAlt = (key.find("alt+") != std::string::npos);
    bool hasCtrl = (key.find("ctrl+") != std::string::npos);
    char lastChar = key.empty() ? '\0' : key.back();
    bool shifted = std::isupper(static_cast<unsigned char>(lastChar)) || std::ispunct(static_cast<unsigned char>(lastChar));
    char lookupChar = shifted ? static_cast<char>(std::tolower(lastChar)) : lastChar;
    WORD mainScan = VirtualPianoPlayer::SCAN_TABLE_AUTO[static_cast<unsigned char>(lookupChar)];
    constexpr WORD SHIFT_SCAN = 0x2A;
    constexpr WORD CTRL_SCAN = 0x1D;
    constexpr WORD ALT_SCAN = 0x38;

    // Build press sequence
    std::vector<INPUT> pressSeq;
    if (shifted && mainScan != 0) {
        INPUT input = {};
        input.type = INPUT_KEYBOARD;
        input.ki.wScan = mainScan;
        input.ki.dwFlags = KEYEVENTF_SCANCODE | KEYEVENTF_KEYUP;
        pressSeq.push_back(input);
    }
    if (hasAlt) {
        INPUT input = {};
        input.type = INPUT_KEYBOARD;
        input.ki.wScan = ALT_SCAN;
        input.ki.dwFlags = KEYEVENTF_SCANCODE;
        pressSeq.push_back(input);
    }
    if (hasCtrl) {
        INPUT input = {};
        input.type = INPUT_KEYBOARD;
        input.ki.wScan = CTRL_SCAN;
        input.ki.dwFlags = KEYEVENTF_SCANCODE;
        pressSeq.push_back(input);
    }
    if (shifted) {
        INPUT input = {};
        input.type = INPUT_KEYBOARD;
        input.ki.wScan = SHIFT_SCAN;
        input.ki.dwFlags = KEYEVENTF_SCANCODE;
        pressSeq.push_back(input);
    }
    if (mainScan != 0) {
        INPUT input = {};
        input.type = INPUT_KEYBOARD;
        input.ki.wScan = mainScan;
        input.ki.dwFlags = KEYEVENTF_SCANCODE;
        pressSeq.push_back(input);
    }
    if (shifted) {
        INPUT input = {};
        input.type = INPUT_KEYBOARD;
        input.ki.wScan = SHIFT_SCAN;
        input.ki.dwFlags = KEYEVENTF_SCANCODE | KEYEVENTF_KEYUP;
        pressSeq.push_back(input);
    }
    if (hasCtrl) {
        INPUT input = {};
        input.type = INPUT_KEYBOARD;
        input.ki.wScan = CTRL_SCAN;
        input.ki.dwFlags = KEYEVENTF_SCANCODE | KEYEVENTF_KEYUP;
        pressSeq.push_back(input);
    }
    if (hasAlt) {
        INPUT input = {};
        input.type = INPUT_KEYBOARD;
        input.ki.wScan = ALT_SCAN;
        input.ki.dwFlags = KEYEVENTF_SCANCODE | KEYEVENTF_KEYUP;
        pressSeq.push_back(input);
    }

    // Build release sequence (simulate full tap)
    std::vector<INPUT> releaseSeq;
    if (hasAlt) {
        INPUT input = {};
        input.type = INPUT_KEYBOARD;
        input.ki.wScan = ALT_SCAN;
        input.ki.dwFlags = KEYEVENTF_SCANCODE;
        releaseSeq.push_back(input);
    }
    if (hasCtrl) {
        INPUT input = {};
        input.type = INPUT_KEYBOARD;
        input.ki.wScan = CTRL_SCAN;
        input.ki.dwFlags = KEYEVENTF_SCANCODE;
        releaseSeq.push_back(input);
    }
    if (shifted) {
        INPUT input = {};
        input.type = INPUT_KEYBOARD;
        input.ki.wScan = SHIFT_SCAN;
        input.ki.dwFlags = KEYEVENTF_SCANCODE;
        releaseSeq.push_back(input);
    }
    if (mainScan != 0) {
        INPUT input = {};
        input.type = INPUT_KEYBOARD;
        input.ki.wScan = mainScan;
        input.ki.dwFlags = KEYEVENTF_SCANCODE | KEYEVENTF_KEYUP;
        releaseSeq.push_back(input);
    }
    if (shifted) {
        INPUT input = {};
        input.type = INPUT_KEYBOARD;
        input.ki.wScan = SHIFT_SCAN;
        input.ki.dwFlags = KEYEVENTF_SCANCODE | KEYEVENTF_KEYUP;
        releaseSeq.push_back(input);
    }
    if (hasCtrl) {
        INPUT input = {};
        input.type = INPUT_KEYBOARD;
        input.ki.wScan = CTRL_SCAN;
        input.ki.dwFlags = KEYEVENTF_SCANCODE | KEYEVENTF_KEYUP;
        releaseSeq.push_back(input);
    }
    if (hasAlt) {
        INPUT input = {};
        input.type = INPUT_KEYBOARD;
        input.ki.wScan = ALT_SCAN;
        input.ki.dwFlags = KEYEVENTF_SCANCODE | KEYEVENTF_KEYUP;
        releaseSeq.push_back(input);
    }
    seq.events_press = std::move(pressSeq);
    seq.events_release = std::move(releaseSeq);
    return seq;
}

NoteEvent::NoteEvent() noexcept
    : time(std::chrono::nanoseconds::zero()),
    note(""), action(EventType::Press), velocity(0),
    isSustain(false), sustainValue(0), trackIndex(-1) {}

NoteEvent::NoteEvent(std::chrono::nanoseconds t, std::string_view n, EventType a, int v, bool s, int sv, int trackIdx) noexcept
    : time(t), note(n), action(a), velocity(v),
    isSustain(s), sustainValue(sv), trackIndex(trackIdx) {}

bool NoteEvent::operator>(const NoteEvent& other) const noexcept {
    return time > other.time;
}

//----------------------------------------------------------------
// NoteEventPool Implementation.
NoteEventPool::NoteEventPool()
    : head(nullptr), current(nullptr), end(nullptr), allocated_count(0)
{
    allocateNewBlock();
}

NoteEventPool::~NoteEventPool() {
    while (head) {
        Block* next = head->next;
        _aligned_free(head);
        head = next;
    }
}

void NoteEventPool::allocateNewBlock() {
    Block* newBlock = static_cast<Block*>(_aligned_malloc(sizeof(Block), CACHE_LINE_SIZE));
    if (!newBlock)
        throw std::bad_alloc();
    newBlock->next = head;
    head = newBlock;
    current = newBlock->data;
    end = current + BLOCK_SIZE;
}

void NoteEventPool::reset() {
    current = head->data;
    allocated_count.store(0, std::memory_order_relaxed);
}

size_t NoteEventPool::getAllocatedCount() const {
    return allocated_count.load(std::memory_order_relaxed);
}

//----------------------------------------------------------------
// PlaybackControl Implementation.
void PlaybackControl::requestSkip(std::chrono::seconds amount) {
    std::lock_guard<std::mutex> lock(mutex);
    pending_command = Command::SKIP;
    command_amount = amount;
    command_processed.store(false, std::memory_order_release);
    SetEvent(VirtualPianoPlayer::command_event); // Signal command event
}

void PlaybackControl::requestRewind(std::chrono::seconds amount) {
    std::lock_guard<std::mutex> lock(mutex);
    pending_command = Command::REWIND;
    command_amount = amount;
    command_processed.store(false, std::memory_order_release);
    SetEvent(VirtualPianoPlayer::command_event); // Signal command event
}

void PlaybackControl::requestSeek(std::chrono::nanoseconds position) {
    std::lock_guard<std::mutex> lock(mutex);
    pending_command = Command::SEEK;
    command_position = std::max(position, std::chrono::nanoseconds::zero());
    command_processed.store(false, std::memory_order_release);
    SetEvent(VirtualPianoPlayer::command_event);
}

bool PlaybackControl::hasCommand() const {
    return (pending_command != Command::NONE) && !command_processed.load(std::memory_order_acquire);
}

PlaybackControl::State PlaybackControl::processCommand(const State& current_state, double speed, size_t /*buffer_size*/) {
    std::lock_guard<std::mutex> lock(mutex);
    if (command_processed.load(std::memory_order_acquire))
        return current_state;
    State new_state = current_state;
    auto scaled = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::duration<double>(command_amount.count() * speed)
    );
    switch (pending_command) {
    case Command::SKIP:
        new_state.position += scaled;
        new_state.needs_reset = true;
        break;
    case Command::REWIND:
        new_state.position = (scaled > new_state.position) ? std::chrono::nanoseconds(0)
            : new_state.position - scaled;
        new_state.needs_reset = true;
        break;
    case Command::SEEK:
        new_state.position = command_position;
        new_state.needs_reset = true;
        break;
    default:
        break;
    }
    command_processed.store(true, std::memory_order_release);
    pending_command = Command::NONE;
    return new_state;
}

//----------------------------------------------------------------
// IsWin7OrWin8_Real: Check if OS is exactly Windows 7 or 8.
bool IsWin7OrWin8_Real() {
    HMODULE hNtdll = GetModuleHandleA("ntdll.dll");
    if (!hNtdll)
        return false;
    auto pRtlGetVersion = reinterpret_cast<RtlGetVersionPtr>(GetProcAddress(hNtdll, "RtlGetVersion"));
    if (!pRtlGetVersion)
        return false;
    RTL_OSVERSIONINFOW info = {};
    info.dwOSVersionInfoSize = sizeof(info);
    if (pRtlGetVersion(&info) != 0)
        return false;
    return (info.dwMajorVersion == 6 && (info.dwMinorVersion == 1 || info.dwMinorVersion == 2));
}

//----------------------------------------------------------------
// VirtualPianoPlayer Implementation.
VirtualPianoPlayer::VirtualPianoPlayer() noexcept(false)
    : processing_pool(std::thread::hardware_concurrency())
{
    try {
        midi::Config::getInstance().loadFromFile("config.json");
    }
    catch (const midi::ConfigException& e) {
        // Never destroy the user's config just because one value or JSON field
        // is invalid. Preserve a backup, report the problem, and use defaults
        // for this launch only.
        std::cerr << "Configuration error: " << e.what() << "\nUsing defaults for this launch only.\n";
        try {
            const auto configPath = midi::Config::resolvePath("config.json");
            const auto backupPath = configPath.parent_path() / "config.invalid.backup.json";
            const auto errorPath = configPath.parent_path() / "config_error.txt";
            if (std::filesystem::exists(configPath)) {
                std::filesystem::copy_file(
                    configPath, backupPath,
                    std::filesystem::copy_options::overwrite_existing);
            }
            std::ofstream errorFile(errorPath, std::ios::trunc);
            if (errorFile)
                errorFile << "MIDI++ Custom Build config load error:\n" << e.what() << "\n";
        }
        catch (const std::exception& backupError) {
            std::cerr << "Could not preserve config error details: " << backupError.what() << "\n";
        }
        midi::Config::getInstance().setDefaults();
    }
    if (IsWin7OrWin8_Real()) {
        MessageBoxA(nullptr,
            "Incompatible OS detected.\nThis software requires Windows 8.1 or later.",
            "Incompatibility Warning",
            MB_ICONERROR | MB_OK);
        throw std::runtime_error("Incompatible OS (Windows 7/8) detected");
    }
    TIMECAPS tc;
    if (timeGetDevCaps(&tc, sizeof(tc)) == TIMERR_NOERROR) {
        UINT minPeriod = std::max(1U, tc.wPeriodMin);
        if (timeBeginPeriod(minPeriod) == TIMERR_NOERROR)
            m_timerResolutionSet = minPeriod;
    }
    auto mappings = define_key_mappings();
    limited_key_mappings = std::move(mappings.first);
    full_key_mappings = std::move(mappings.second);
    note_buffer.reserve(1 << 20);
    waitable_timer = CreateWaitableTimerEx(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!waitable_timer) {
        waitable_timer = CreateWaitableTimer(nullptr, FALSE, nullptr);
        if (!waitable_timer)
            throw std::runtime_error("Failed to create waitable timer");
    }
    command_event = CreateEvent(nullptr, TRUE, FALSE, nullptr);
    if (!command_event) {
        CloseHandle(waitable_timer);
        throw std::runtime_error("Failed to create command event");
    }
    try {
        sustain_key_code = stringToVK(midi::Config::getInstance().hotkeys.SUSTAIN_KEY);
        volume_up_key_code = vkToScanCode(stringToVK(midi::Config::getInstance().hotkeys.VOLUME_UP_KEY));
        volume_down_key_code = vkToScanCode(stringToVK(midi::Config::getInstance().hotkeys.VOLUME_DOWN_KEY));
    }
    catch (const std::exception& e) {
        throw std::runtime_error(std::string("Error mapping hotkeys: ") + e.what());
    }
    if (sustain_key_code == 0 || volume_up_key_code == 0 || volume_down_key_code == 0)
        throw std::runtime_error("Invalid hotkey configuration. Check your config file.");
    hotkey_thread = std::make_unique<std::jthread>(&VirtualPianoPlayer::hotkey_listener, this);

    __timer_init();
    inv_cpu_freq = 1.0 / __cpu_freq;  
    time_factor = inv_cpu_freq * 1e9 * current_speed;
    SyscallNumber = GetNtUserSendInputSyscallNumber();
    initializeKeyCache();
}
VirtualPianoPlayer::~VirtualPianoPlayer() {
    if (isSustainPressed) {
        releaseKey(sustain_key_code);
        isSustainPressed = false;
    }
    // Stop playback thread.
    should_stop.store(true, std::memory_order_release);
    signalPlayback();
    if (playback_thread && playback_thread->joinable())
        playback_thread->join();
    if (command_event)
        CloseHandle(command_event);
    if (waitable_timer)
        CloseHandle(waitable_timer);
    if (m_timerResolutionSet != 0) {
        timeEndPeriod(m_timerResolutionSet);
        m_timerResolutionSet = 0;
    }
    // Now stop the hotkey thread.
    hotkey_stop.store(true, std::memory_order_release);
    if (hotkey_thread && hotkey_thread->joinable())
        hotkey_thread->join();
}

std::chrono::nanoseconds VirtualPianoPlayer::get_adjusted_time() noexcept {
    if (paused.load(std::memory_order_relaxed)) return total_adjusted_time;
    if (inv_cpu_freq == 0.0 || rdtsc_timer_status() != RDTSC_TIMER_READY) {
        return total_adjusted_time; // shouldn't happen but safety first
    }
    unsigned long long current_tsc = __rdtsc();
    unsigned long long tick_diff = current_tsc - last_resume_tsc;
    auto adjusted_ns = static_cast<std::chrono::nanoseconds::rep>(
        static_cast<double>(tick_diff) * time_factor + 0.5);
    return total_adjusted_time + std::chrono::nanoseconds(adjusted_ns);
}
void VirtualPianoPlayer::prepare_event_queue() {
    std::lock_guard<std::mutex> lock(buffer_mutex);
    note_buffer.clear();
    event_pool.reset();

    for (const auto& e : note_events) {
        EventType act = e.action;
        auto time_ns = e.time;
        int vel = e.velocity;
        int tIdx = e.trackIndex;
        bool isSust = (e.note_or_control == "sustain");
        int sVal = isSust ? (vel & 0xFF) : 0;
        int realVel = isSust ? 0 : vel;
        note_buffer.push_back(event_pool.allocate(time_ns, e.note_or_control, act, realVel, isSust, sVal, tIdx));
    }

    // Playback transformations operate only on the prepared event queue.  The
    // parsed MIDI and its source timestamps remain untouched.
    std::stable_sort(note_buffer.begin(), note_buffer.end(),
        [](const NoteEvent* a, const NoteEvent* b) {
            if (a->time != b->time)
                return a->time < b->time;
            return a->action == EventType::Release && b->action == EventType::Press;
        });

    apply_humanizer();
    apply_repeated_note_gap();

    // Both transforms can move releases earlier and the humanizer can move
    // presses later, so restore one globally ordered queue before playback.
    std::stable_sort(note_buffer.begin(), note_buffer.end(),
        [](const NoteEvent* a, const NoteEvent* b) {
            if (a->time != b->time)
                return a->time < b->time;
            return a->action == EventType::Release && b->action == EventType::Press;
        });
}

void VirtualPianoPlayer::apply_humanizer() {
    const auto& cfg = midi::Config::getInstance();
    const auto& settings = cfg.humanizer;
    const auto& advanced = cfg.humanizerAdvanced;
    const auto& optimizer = cfg.playability;
    const bool humanizerEnabled = settings.ENABLED;
    if (!humanizerEnabled && !optimizer.ENABLED)
        return;

    using ns = std::chrono::nanoseconds;
    const auto minimumNoteLength = std::chrono::milliseconds(1);
    const auto chordWindow = std::chrono::milliseconds(settings.CHORD_DETECTION_WINDOW_MS);

    enum class Hand : uint8_t { Left, Right };
    enum Finger : int { Thumb = 0, Index = 1, Middle = 2, Ring = 3, Pinky = 4 };

    struct LogicalNote {
        NoteEvent* press = nullptr;
        NoteEvent* release = nullptr;
        ns originalPress{ 0 };
        ns originalRelease{ 0 };
        int pitch = 60;
        int trackIndex = -1;
        Hand hand = Hand::Right;
        bool dropped = false;
    };

    struct HandGroup {
        ns originalStart{ 0 };
        std::vector<size_t> members;
    };

    auto mix64 = [](uint64_t x) noexcept {
        x += 0x9e3779b97f4a7c15ULL;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
        return x ^ (x >> 31);
    };

    uint64_t sessionSeed = settings.PERFORMANCE_SEED;
    if (settings.RANDOMIZE_EACH_PLAY) {
        sessionSeed ^= static_cast<uint64_t>(
            std::chrono::high_resolution_clock::now().time_since_epoch().count());
    }

    auto unitRandom = [&](uint64_t key) noexcept -> double {
        const uint64_t value = mix64(key ^ sessionSeed);
        // 53-bit fraction in [0, 1).
        return static_cast<double>(value >> 11) * (1.0 / 9007199254740992.0);
    };

    auto millisToNs = [](double ms) noexcept -> ns {
        if (ms <= 0.0)
            return ns(0);
        return ns(static_cast<ns::rep>(ms * 1000000.0 + 0.5));
    };


    // Build a tempo timeline in real time so optional tempo-aware timing can
    // tighten fast passages and relax slower passages without changing the
    // user's stored preset values.
    std::vector<std::pair<ns, double>> tempoTimeline;
    tempoTimeline.push_back({ ns::zero(), 120.0 });
    if (advanced.TEMPO_AWARE_ENABLED && midi_file.division != 0 && (midi_file.division & 0x8000) == 0) {
        auto changes = midi_file.tempoChanges;
        std::sort(changes.begin(), changes.end(), [](const TempoChange& a, const TempoChange& b) { return a.tick < b.tick; });
        uint32_t currentTick = 0;
        uint32_t currentTempo = 500000; // 120 BPM
        ns currentTime = ns::zero();
        tempoTimeline.clear();
        tempoTimeline.push_back({ currentTime, 120.0 });
        for (const auto& change : changes) {
            if (change.tick < currentTick || change.microsecondsPerQuarter == 0)
                continue;
            const uint64_t deltaTicks = static_cast<uint64_t>(change.tick - currentTick);
            const long double deltaMicros = static_cast<long double>(deltaTicks) *
                static_cast<long double>(currentTempo) / static_cast<long double>(midi_file.division);
            currentTime += std::chrono::duration_cast<ns>(std::chrono::duration<long double, std::micro>(deltaMicros));
            currentTick = change.tick;
            currentTempo = change.microsecondsPerQuarter;
            const double bpm = 60000000.0 / static_cast<double>(currentTempo);
            tempoTimeline.push_back({ currentTime, bpm });
        }
    }

    auto timingScaleAt = [&](ns when) noexcept -> double {
        if (!advanced.TEMPO_AWARE_ENABLED || tempoTimeline.empty())
            return 1.0;
        double bpm = tempoTimeline.front().second;
        for (const auto& point : tempoTimeline) {
            if (point.first > when)
                break;
            bpm = point.second;
        }
        if (bpm <= 70.0)
            return 1.15;
        if (bpm < 120.0)
            return 1.0 + ((120.0 - bpm) / 50.0) * 0.15;
        return std::clamp(120.0 / std::max(120.0, bpm), 0.55, 1.0);
    };

    // Pair each Note On with its Note Off.  Pairing is track-aware so two
    // tracks playing the same pitch do not steal each other's release event.
    std::unordered_map<std::string, std::vector<NoteEvent*>> eventsByVoice;
    for (auto* event : note_buffer) {
        if (event->isSustain)
            continue;
        std::string key(event->note);
        key += '#';
        key += std::to_string(event->trackIndex);
        eventsByVoice[key].push_back(event);
    }

    std::vector<LogicalNote> notes;
    notes.reserve(note_buffer.size() / 2);
    const auto handlingMode = midi::Config::getInstance().playback.noteHandlingMode;

    for (auto& [voice, events] : eventsByVoice) {
        std::stable_sort(events.begin(), events.end(),
            [](const NoteEvent* a, const NoteEvent* b) {
                if (a->time != b->time)
                    return a->time < b->time;
                return a->action == EventType::Release && b->action == EventType::Press;
            });

        std::vector<NoteEvent*> activePresses;
        std::unordered_map<NoteEvent*, NoteEvent*> releaseForPress;

        for (auto* event : events) {
            if (event->action == EventType::Press) {
                activePresses.push_back(event);
                continue;
            }
            if (activePresses.empty())
                continue;

            size_t pressIndex = 0;
            if (handlingMode == midi::NoteHandlingMode::LIFO)
                pressIndex = activePresses.size() - 1;

            NoteEvent* matchedPress = activePresses[pressIndex];
            releaseForPress[matchedPress] = event;
            activePresses.erase(activePresses.begin() + static_cast<std::ptrdiff_t>(pressIndex));
        }

        for (auto* event : events) {
            if (event->action != EventType::Press)
                continue;
            auto it = releaseForPress.find(event);
            if (it == releaseForPress.end())
                continue;

            LogicalNote n;
            n.press = event;
            n.release = it->second;
            n.originalPress = event->time;
            n.originalRelease = it->second->time;
            n.pitch = note_name_to_midi(event->note);
            n.trackIndex = event->trackIndex;
            notes.push_back(n);
        }
    }

    if (notes.empty())
        return;

    std::stable_sort(notes.begin(), notes.end(),
        [](const LogicalNote& a, const LogicalNote& b) {
            if (a.originalPress != b.originalPress)
                return a.originalPress < b.originalPress;
            if (a.pitch != b.pitch)
                return a.pitch < b.pitch;
            return a.trackIndex < b.trackIndex;
        });

    // Track register is a useful hand clue when a MIDI uses separate left- and
    // right-hand tracks.  A strongly low/high median gets priority; ambiguous
    // tracks fall back to local register and chord shape.
    std::unordered_map<int, std::vector<int>> pitchesByTrack;
    for (const auto& n : notes)
        pitchesByTrack[n.trackIndex].push_back(n.pitch);

    std::unordered_map<int, int> trackMedian;
    for (auto& [track, pitches] : pitchesByTrack) {
        std::sort(pitches.begin(), pitches.end());
        trackMedian[track] = pitches[pitches.size() / 2];
    }

    // Explicit piano-track naming is the strongest clue when present. Many
    // piano MIDIs label their two staves/tracks as left/bass and right/treble.
    // When names are absent, register and continuity remain the fallback.
    std::unordered_map<int, int> trackHandHint; // -1 left, +1 right, 0 unknown
    auto lowerText = [](std::string value) {
        std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return value;
    };
    for (const auto& [track, median] : trackMedian) {
        std::string name;
        if (track >= 0 && static_cast<size_t>(track) < midi_file.tracks.size())
            name = lowerText(midi_file.tracks[static_cast<size_t>(track)].name);
        int hint = 0;
        const bool leftNamed = name.find("left hand") != std::string::npos || name == "lh" ||
            name.find("bass clef") != std::string::npos || name.find("bass staff") != std::string::npos ||
            name.find("lower staff") != std::string::npos || name.find("left") != std::string::npos;
        const bool rightNamed = name.find("right hand") != std::string::npos || name == "rh" ||
            name.find("treble clef") != std::string::npos || name.find("treble staff") != std::string::npos ||
            name.find("upper staff") != std::string::npos || name.find("right") != std::string::npos;
        if (leftNamed && !rightNamed) hint = -1;
        else if (rightNamed && !leftNamed) hint = 1;
        else if (name == "bass" && median <= 60) hint = -1;
        else if (name == "treble" && median >= 60) hint = 1;
        trackHandHint[track] = hint;
    }

    for (auto& n : notes) {
        const int median = trackMedian[n.trackIndex];
        const int hint = advanced.BETTER_HAND_INFERENCE ? trackHandHint[n.trackIndex] : 0;
        if (hint < 0)
            n.hand = Hand::Left;
        else if (hint > 0)
            n.hand = Hand::Right;
        else if (median <= 55)
            n.hand = Hand::Left;
        else if (median >= 65)
            n.hand = Hand::Right;
        else
            n.hand = (n.pitch < 60) ? Hand::Left : Hand::Right;
    }

    // Build onset groups from ORIGINAL Note On times.  Humanization never
    // feeds back into chord detection, so rerunning playback is stable.
    std::vector<std::vector<size_t>> onsetGroups;
    for (size_t i = 0; i < notes.size();) {
        const ns groupStart = notes[i].originalPress;
        std::vector<size_t> group;
        size_t j = i;
        while (j < notes.size() && notes[j].originalPress - groupStart <= chordWindow) {
            group.push_back(j);
            ++j;
        }
        onsetGroups.push_back(std::move(group));
        i = j;
    }

    // Refine hand assignment inside simultaneous groups.  Wide groups that
    // straddle middle C are split at the largest pitch gap; close clusters stay
    // together as one hand, including two-note dyads.
    for (const auto& group : onsetGroups) {
        if (group.size() < 2)
            continue;

        std::vector<size_t> byPitch = group;
        std::sort(byPitch.begin(), byPitch.end(), [&](size_t a, size_t b) {
            return notes[a].pitch < notes[b].pitch;
        });

        bool hasStrongLeftTrack = false;
        bool hasStrongRightTrack = false;
        for (size_t idx : byPitch) {
            const int track = notes[idx].trackIndex;
            const int median = trackMedian[track];
            const int hint = advanced.BETTER_HAND_INFERENCE ? trackHandHint[track] : 0;
            hasStrongLeftTrack |= (hint < 0) || (median <= 55);
            hasStrongRightTrack |= (hint > 0) || (median >= 65);
        }
        if (hasStrongLeftTrack && hasStrongRightTrack)
            continue; // explicit track/register evidence is stronger than pitch split

        int largestGap = -1;
        size_t splitAfter = 0;
        for (size_t k = 0; k + 1 < byPitch.size(); ++k) {
            const int gap = notes[byPitch[k + 1]].pitch - notes[byPitch[k]].pitch;
            if (gap > largestGap) {
                largestGap = gap;
                splitAfter = k;
            }
        }

        const int low = notes[byPitch.front()].pitch;
        const int high = notes[byPitch.back()].pitch;
        const int span = high - low;
        const bool straddlesMiddleC = low < 60 && high >= 60;
        const bool obviousTwoHandDyad = byPitch.size() == 2 && straddlesMiddleC && largestGap >= 13;
        const bool obviousTwoHandGroup = byPitch.size() >= 3 && straddlesMiddleC && span >= 12 && largestGap >= 5;

        if (obviousTwoHandDyad || obviousTwoHandGroup) {
            for (size_t k = 0; k <= splitAfter; ++k)
                notes[byPitch[k]].hand = Hand::Left;
            for (size_t k = splitAfter + 1; k < byPitch.size(); ++k)
                notes[byPitch[k]].hand = Hand::Right;
        }
        else {
            // If a compact chord was split only because it crossed C4, keep it
            // as one physical hand based on the chord's center of gravity.
            long pitchTotal = 0;
            for (size_t idx : byPitch)
                pitchTotal += notes[idx].pitch;
            const double averagePitch = static_cast<double>(pitchTotal) / static_cast<double>(byPitch.size());
            const Hand chordHand = averagePitch < 60.0 ? Hand::Left : Hand::Right;
            for (size_t idx : byPitch)
                notes[idx].hand = chordHand;
        }
    }


    if (advanced.BETTER_HAND_INFERENCE) {
        // Track where each hand has recently been instead of re-splitting every
        // ambiguous note around middle C. This allows both hands to travel into
        // either staff/register while still favoring physically nearby motion.
        double leftCenter = 48.0;   // C3
        double rightCenter = 67.0;  // G4
        for (const auto& group : onsetGroups) {
            for (size_t idx : group) {
                if (trackHandHint[notes[idx].trackIndex] != 0)
                    continue;
                const double pitch = static_cast<double>(notes[idx].pitch);
                double leftCost = std::abs(pitch - leftCenter);
                double rightCost = std::abs(pitch - rightCenter);
                if (pitch > rightCenter + 7.0) leftCost += 8.0;
                if (pitch < leftCenter - 7.0) rightCost += 8.0;
                notes[idx].hand = leftCost <= rightCost ? Hand::Left : Hand::Right;
            }

            auto collectHand = [&](Hand hand) {
                std::vector<size_t> out;
                for (size_t idx : group)
                    if (notes[idx].hand == hand) out.push_back(idx);
                return out;
            };
            auto left = collectHand(Hand::Left);
            auto right = collectHand(Hand::Right);

            // Rebalance an otherwise playable <=10-note gesture so one hand is
            // not assigned six notes while the other hand still has fingers free.
            while (left.size() > 5 && right.size() < 5) {
                auto it = std::max_element(left.begin(), left.end(), [&](size_t a, size_t b) { return notes[a].pitch < notes[b].pitch; });
                notes[*it].hand = Hand::Right;
                right.push_back(*it);
                left.erase(it);
            }
            while (right.size() > 5 && left.size() < 5) {
                auto it = std::min_element(right.begin(), right.end(), [&](size_t a, size_t b) { return notes[a].pitch < notes[b].pitch; });
                notes[*it].hand = Hand::Left;
                left.push_back(*it);
                right.erase(it);
            }

            if (!left.empty()) {
                double average = 0.0;
                for (size_t idx : left) average += notes[idx].pitch;
                average /= static_cast<double>(left.size());
                leftCenter = leftCenter * 0.60 + average * 0.40;
            }
            if (!right.empty()) {
                double average = 0.0;
                for (size_t idx : right) average += notes[idx].pitch;
                average /= static_cast<double>(right.size());
                rightCenter = rightCenter * 0.60 + average * 0.40;
            }
        }
    }

    // Identify a likely melodic voice for optional melody-priority timing and
    // for the optimizer's importance scoring. Right-hand continuity is favored,
    // but the highest global voice remains a fallback.
    std::unordered_set<NoteEvent*> melodyPresses;
    std::unordered_map<NoteEvent*, size_t> onsetSize;
    int previousMelodyPitch = -1;
    for (const auto& group : onsetGroups) {
        for (size_t idx : group)
            onsetSize[notes[idx].press] = group.size();
        if (group.empty())
            continue;
        size_t best = group.front();
        double bestScore = -1e9;
        for (size_t idx : group) {
            const auto& n = notes[idx];
            double score = static_cast<double>(n.pitch) * 1.5 + static_cast<double>(n.press->velocity) * 0.05;
            if (n.hand == Hand::Right) score += 18.0;
            if (previousMelodyPitch >= 0) score -= std::abs(n.pitch - previousMelodyPitch) * 0.75;
            if (score > bestScore) {
                bestScore = score;
                best = idx;
            }
        }
        melodyPresses.insert(notes[best].press);
        previousMelodyPitch = notes[best].pitch;
    }

    size_t optimizerDroppedCount = 0;
    if (optimizer.ENABLED) {
        const ns optimizerWindow = std::chrono::milliseconds(optimizer.SIMULTANEOUS_WINDOW_MS);
        auto importance = [&](size_t idx, int lowPitch, int highPitch) {
            const auto& n = notes[idx];
            double score = static_cast<double>(n.press->velocity);
            if (melodyPresses.count(n.press)) score += 500.0;
            if (n.pitch == lowPitch) score += 350.0;   // bass anchor
            if (n.pitch == highPitch) score += 300.0; // top voice
            score += (n.hand == Hand::Left ? (127 - n.pitch) : n.pitch) * 0.12;
            return score;
        };

        for (size_t i = 0; i < notes.size();) {
            const ns start = notes[i].originalPress;
            std::vector<size_t> group;
            size_t j = i;
            while (j < notes.size() && notes[j].originalPress - start <= optimizerWindow) {
                group.push_back(j);
                ++j;
            }
            int lowPitch = 127, highPitch = 0;
            for (size_t idx : group) {
                lowPitch = std::min(lowPitch, notes[idx].pitch);
                highPitch = std::max(highPitch, notes[idx].pitch);
            }

            auto trimHand = [&](Hand hand) {
                std::vector<size_t> candidates;
                for (size_t idx : group)
                    if (!notes[idx].dropped && notes[idx].hand == hand) candidates.push_back(idx);
                if (candidates.size() <= static_cast<size_t>(optimizer.MAX_NOTES_PER_HAND))
                    return;
                std::stable_sort(candidates.begin(), candidates.end(), [&](size_t a, size_t b) {
                    return importance(a, lowPitch, highPitch) > importance(b, lowPitch, highPitch);
                });
                for (size_t k = static_cast<size_t>(optimizer.MAX_NOTES_PER_HAND); k < candidates.size(); ++k) {
                    notes[candidates[k]].dropped = true;
                    ++optimizerDroppedCount;
                }
            };
            trimHand(Hand::Left);
            trimHand(Hand::Right);

            std::vector<size_t> kept;
            for (size_t idx : group)
                if (!notes[idx].dropped) kept.push_back(idx);
            if (kept.size() > static_cast<size_t>(optimizer.MAX_SIMULTANEOUS_NOTES)) {
                std::stable_sort(kept.begin(), kept.end(), [&](size_t a, size_t b) {
                    return importance(a, lowPitch, highPitch) > importance(b, lowPitch, highPitch);
                });
                for (size_t k = static_cast<size_t>(optimizer.MAX_SIMULTANEOUS_NOTES); k < kept.size(); ++k) {
                    notes[kept[k]].dropped = true;
                    ++optimizerDroppedCount;
                }
            }
            i = j;
        }
        if (optimizerDroppedCount > 0)
            std::cout << "[Playability] Simplified " << optimizerDroppedCount << " simultaneous note(s) to respect 5 fingers per hand / 10 total.\n";
    }

    // Convert each onset group into at most one gesture per hand.  A gesture
    // may be a single melody note or a 2-5 note chord.
    std::vector<HandGroup> leftGroups;
    std::vector<HandGroup> rightGroups;
    for (const auto& group : onsetGroups) {
        HandGroup left;
        HandGroup right;
        left.originalStart = notes[group.front()].originalPress;
        right.originalStart = left.originalStart;

        for (size_t idx : group) {
            if (notes[idx].dropped)
                continue;
            if (notes[idx].hand == Hand::Left)
                left.members.push_back(idx);
            else
                right.members.push_back(idx);
        }
        if (!left.members.empty())
            leftGroups.push_back(std::move(left));
        if (!right.members.empty())
            rightGroups.push_back(std::move(right));
    }

    auto makeFingerPositions = [&](size_t count, int span, uint64_t seed) {
        // Positions are low-pitch -> high-pitch across one hand.  The same
        // positional subsets are mirrored into actual LH/RH finger names.
        std::vector<int> positions;
        if (count >= 5) {
            positions = { 0, 1, 2, 3, 4 };
        }
        else if (count == 4) {
            const double r = unitRandom(seed ^ 0x401ULL);
            if (r < 0.48)      positions = { 0, 1, 2, 4 }; // most often omit ring position
            else if (r < 0.78) positions = { 0, 2, 3, 4 }; // omit index position
            else               positions = { 0, 1, 3, 4 }; // omit middle position
        }
        else if (count == 3) {
            const double r = unitRandom(seed ^ 0x301ULL);
            if (r < 0.62)      positions = { 0, 2, 4 }; // outer fingers + middle
            else if (r < 0.80) positions = { 0, 1, 4 };
            else if (r < 0.91) positions = { 0, 3, 4 };
            else if (r < 0.96) positions = { 0, 1, 2 };
            else               positions = { 0, 2, 3 };
        }
        else if (count == 2) {
            // Wider dyads naturally use wider finger spans.
            if (span <= 2)      positions = { 0, 1 };
            else if (span <= 5) positions = { 0, 2 };
            else if (span <= 8) positions = { 0, 3 };
            else                positions = { 0, 4 };
        }
        return positions;
    };

    auto pressPriority = [](Hand hand, int finger) noexcept {
        if (hand == Hand::Right) {
            // User's RH tendency: thumb -> middle -> pinky -> index -> ring.
            static constexpr int rank[5] = { 0, 3, 1, 4, 2 };
            return rank[finger];
        }
        // Mirrored LH tendency: pinky -> middle -> thumb -> ring -> index.
        static constexpr int rank[5] = { 2, 4, 1, 3, 0 };
        return rank[finger];
    };

    auto humanizeHandGroups = [&](std::vector<HandGroup>& groups, Hand hand) {
        for (size_t groupIndex = 0; groupIndex < groups.size(); ++groupIndex) {
            auto& group = groups[groupIndex];
            const size_t count = group.members.size();
            if (count < 2 || count > 5)
                continue;

            std::sort(group.members.begin(), group.members.end(), [&](size_t a, size_t b) {
                return notes[a].pitch < notes[b].pitch;
            });

            const int span = notes[group.members.back()].pitch - notes[group.members.front()].pitch;
            uint64_t seed = static_cast<uint64_t>(group.originalStart.count());
            seed ^= static_cast<uint64_t>(hand == Hand::Left ? 0x4c48414e44ULL : 0x5248414e44ULL);
            for (size_t idx : group.members)
                seed = mix64(seed ^ static_cast<uint64_t>((notes[idx].pitch + 1) * 131 + (notes[idx].trackIndex + 7) * 17));

            const auto positions = makeFingerPositions(count, span, seed);
            if (positions.size() != count)
                continue;

            struct FingeredNote { size_t noteIndex; int finger; };
            std::vector<FingeredNote> fingered;
            fingered.reserve(count);
            for (size_t i = 0; i < count; ++i) {
                const int position = positions[i];
                const int finger = hand == Hand::Right ? position : (4 - position);
                fingered.push_back({ group.members[i], finger });
            }

            std::stable_sort(fingered.begin(), fingered.end(), [&](const FingeredNote& a, const FingeredNote& b) {
                return pressPriority(hand, a.finger) < pressPriority(hand, b.finger);
            });

            double countScale = 1.0;
            if (count == 2) countScale = 0.45;
            else if (count == 3) countScale = 0.65;
            else if (count == 4) countScale = 0.85;

            const double tempoScale = timingScaleAt(group.originalStart);
            double minPressSpreadMs = static_cast<double>(settings.CHORD_PRESS_MIN_SPREAD_MS) * tempoScale;
            double maxPressSpreadMs = settings.CHORD_PRESS_MAX_SPREAD_MS * countScale * tempoScale;
            if (minPressSpreadMs > maxPressSpreadMs)
                std::swap(minPressSpreadMs, maxPressSpreadMs);

            // Keep the gesture before the next same-hand gesture when one is
            // known, but otherwise honor the user's configured range. The 90%
            // cap still permits deliberately sloppy timing at high settings.
            if (groupIndex + 1 < groups.size()) {
                const double ioiMs = std::chrono::duration<double, std::milli>(
                    groups[groupIndex + 1].originalStart - group.originalStart).count();
                if (ioiMs > 0.0) {
                    const double speedCapMs = std::max(0.0, ioiMs * 0.90);
                    maxPressSpreadMs = std::min(maxPressSpreadMs, speedCapMs);
                    minPressSpreadMs = std::min(minPressSpreadMs, maxPressSpreadMs);
                }
            }

            double shortestNoteMs = 1e12;
            for (size_t idx : group.members) {
                const double durationMs = std::chrono::duration<double, std::milli>(
                    notes[idx].originalRelease - notes[idx].originalPress).count();
                shortestNoteMs = std::min(shortestNoteMs, durationMs);
            }
            const double noteLengthCapMs = std::max(0.0, shortestNoteMs - 1.0);
            maxPressSpreadMs = std::min(maxPressSpreadMs, noteLengthCapMs);
            minPressSpreadMs = std::min(minPressSpreadMs, maxPressSpreadMs);

            const double targetPressSpreadMs = minPressSpreadMs +
                (maxPressSpreadMs - minPressSpreadMs) * unitRandom(seed ^ 0xA050ULL);

            // Build per-finger step weights, then normalize them so the final
            // non-simultaneous finger lands at the chosen target spread. This
            // guarantees a visible minimum when the MIDI leaves enough room.
            std::vector<double> stepWeights(count > 1 ? count - 1 : 0, 0.0);
            double totalWeight = 0.0;
            for (size_t hit = 1; hit < fingered.size(); ++hit) {
                const double togetherRoll = unitRandom(seed ^ (0xA100ULL + hit * 31ULL));
                const bool together = togetherRoll < (settings.SIMULTANEOUS_FINGER_CHANCE_PERCENT / 100.0);
                if (!together) {
                    const double weight = 0.70 + 0.60 * unitRandom(seed ^ (0xA200ULL + hit * 47ULL));
                    stepWeights[hit - 1] = weight;
                    totalWeight += weight;
                }
            }
            if (totalWeight <= 0.0 && count > 1 && targetPressSpreadMs > 0.0) {
                stepWeights.back() = 1.0;
                totalWeight = 1.0;
            }

            double cumulativeWeight = 0.0;
            for (size_t hit = 0; hit < fingered.size(); ++hit) {
                if (hit > 0)
                    cumulativeWeight += stepWeights[hit - 1];

                const double offsetMs = (totalWeight > 0.0)
                    ? targetPressSpreadMs * (cumulativeWeight / totalWeight)
                    : 0.0;

                LogicalNote& n = notes[fingered[hit].noteIndex];
                if (advanced.MELODY_PRIORITY_ENABLED && melodyPresses.count(n.press)) {
                    n.press->time = n.originalPress;
                    continue;
                }
                const ns candidate = group.originalStart + millisToNs(offsetMs);
                ns newPress = std::max(n.originalPress, candidate);
                const ns latestSafePress = n.originalRelease - minimumNoteLength;
                if (latestSafePress >= n.originalPress)
                    newPress = std::min(newPress, latestSafePress);
                else
                    newPress = n.originalPress;
                n.press->time = newPress;
            }

            // Release variation is independent of strike order. One finger
            // remains at the original MIDI Note Off, at least one other finger
            // aims for the selected early-release spread, and the rest vary in
            // between. No note is ever extended beyond its original release.
            double minReleaseSpreadMs = static_cast<double>(settings.CHORD_RELEASE_MIN_SPREAD_MS) * tempoScale;
            double maxReleaseSpreadMs = settings.CHORD_RELEASE_MAX_SPREAD_MS * countScale * tempoScale;
            if (minReleaseSpreadMs > maxReleaseSpreadMs)
                std::swap(minReleaseSpreadMs, maxReleaseSpreadMs);

            double targetReleaseSpreadMs = minReleaseSpreadMs +
                (maxReleaseSpreadMs - minReleaseSpreadMs) * unitRandom(seed ^ 0xB050ULL);

            const size_t releaseAnchor = static_cast<size_t>(
                unitRandom(seed ^ 0xB001ULL) * static_cast<double>(count)) % count;
            size_t maxEarlyIndex = (releaseAnchor + 1 + static_cast<size_t>(
                unitRandom(seed ^ 0xB002ULL) * static_cast<double>(count - 1))) % count;
            if (maxEarlyIndex == releaseAnchor)
                maxEarlyIndex = (releaseAnchor + 1) % count;

            double previousEarlyMs = 0.0;
            for (size_t i = 0; i < count; ++i) {
                LogicalNote& n = notes[group.members[i]];
                double earlyMs = 0.0;

                if (i == maxEarlyIndex) {
                    earlyMs = targetReleaseSpreadMs;
                }
                else if (i != releaseAnchor && targetReleaseSpreadMs > 0.0) {
                    const double r = unitRandom(seed ^ (0xB100ULL + i * 59ULL));
                    const double sameChance = settings.SIMULTANEOUS_FINGER_CHANCE_PERCENT / 100.0;
                    if (i > 0 && r < sameChance * 0.55) {
                        earlyMs = previousEarlyMs;
                    }
                    else {
                        earlyMs = targetReleaseSpreadMs *
                            (0.15 + 0.75 * unitRandom(seed ^ (0xB200ULL + i * 71ULL)));
                    }
                }
                previousEarlyMs = earlyMs;

                ns candidate = n.originalRelease - millisToNs(earlyMs);
                const ns earliestSafeRelease = n.press->time + minimumNoteLength;
                if (candidate < earliestSafeRelease)
                    candidate = earliestSafeRelease;
                if (candidate < n.release->time)
                    n.release->time = candidate;
            }
        }
    };

    if (humanizerEnabled) {
        humanizeHandGroups(leftGroups, Hand::Left);
        humanizeHandGroups(rightGroups, Hand::Right);
    }

    if (humanizerEnabled && settings.SEQUENTIAL_ARTICULATION &&
        settings.SEQUENTIAL_MAX_GAP_MS > 0 &&
        settings.SEQUENTIAL_TRIGGER_WINDOW_MS > 0) {

        auto articulateGroups = [&](std::vector<HandGroup>& groups, Hand hand) {
            for (size_t g = 0; g + 1 < groups.size(); ++g) {
                auto& current = groups[g];
                auto& next = groups[g + 1];
                if (current.members.empty() || next.members.empty())
                    continue;

                ns nextPress = notes[next.members.front()].press->time;
                for (size_t idx : next.members)
                    nextPress = std::min(nextPress, notes[idx].press->time);

                for (size_t idx : current.members) {
                    LogicalNote& n = notes[idx];

                    // Apply articulation to ordinary notes too, not only chord
                    // members. We only touch a note when the next same-hand
                    // gesture begins close to its original Note Off.
                    const double releaseToNextMs = std::chrono::duration<double, std::milli>(
                        next.originalStart - n.originalRelease).count();
                    const double triggerMs = static_cast<double>(settings.SEQUENTIAL_TRIGGER_WINDOW_MS);
                    if (releaseToNextMs < -triggerMs || releaseToNextMs > triggerMs)
                        continue;

                    int nearestDistance = 127;
                    bool samePitchNext = false;
                    for (size_t nextIdx : next.members) {
                        const int distance = std::abs(notes[nextIdx].pitch - n.pitch);
                        nearestDistance = std::min(nearestDistance, distance);
                        samePitchNext |= (distance == 0);
                    }

                    // Repeated notes keep the dedicated hard gap pass afterward.
                    if (samePitchNext)
                        continue;

                    uint64_t seed = static_cast<uint64_t>(current.originalStart.count());
                    seed ^= static_cast<uint64_t>((n.pitch + 3) * 193 + (nearestDistance + 1) * 389);
                    seed ^= static_cast<uint64_t>(hand == Hand::Left ? 0x4c534551ULL : 0x52534551ULL);

                    const double sequentialScale = timingScaleAt(current.originalStart);
                    double minGapMs = static_cast<double>(settings.SEQUENTIAL_MIN_GAP_MS) * sequentialScale;
                    double maxGapMs = static_cast<double>(settings.SEQUENTIAL_MAX_GAP_MS) * sequentialScale;
                    if (minGapMs > maxGapMs)
                        std::swap(minGapMs, maxGapMs);

                    // Larger jumps normally need a little more physical air.
                    double intervalScale = 0.70;
                    if (nearestDistance <= 2) intervalScale = 0.65;
                    else if (nearestDistance <= 5) intervalScale = 0.80;
                    else if (nearestDistance <= 8) intervalScale = 0.92;
                    else if (nearestDistance <= 12) intervalScale = 1.00;
                    else intervalScale = 1.08;

                    // Keep the configured minimum as the user's floor when
                    // timing permits; pitch distance mainly changes the upper
                    // end of the range.
                    maxGapMs *= intervalScale;
                    maxGapMs = std::min(maxGapMs, 1000.0);
                    maxGapMs = std::max(maxGapMs, minGapMs);

                    const double desiredGapMs = minGapMs +
                        (maxGapMs - minGapMs) * unitRandom(seed ^ 0xC101ULL);
                    if (desiredGapMs <= 0.0)
                        continue;

                    ns targetRelease = nextPress - millisToNs(desiredGapMs);
                    const ns earliestSafeRelease = n.press->time + minimumNoteLength;
                    if (targetRelease < earliestSafeRelease)
                        targetRelease = earliestSafeRelease;

                    // If the MIDI already contains a larger natural gap, leave
                    // it alone. Otherwise create the requested human key-up gap
                    // by ending the current note early; never delay the next note.
                    if (targetRelease < nextPress && targetRelease < n.release->time)
                        n.release->time = targetRelease;
                }
            }
        };

        articulateGroups(leftGroups, Hand::Left);
        articulateGroups(rightGroups, Hand::Right);
    }


    if (humanizerEnabled && advanced.VELOCITY_HUMANIZER_ENABLED) {
        for (auto& n : notes) {
            if (n.dropped || !n.press)
                continue;
            uint64_t seed = static_cast<uint64_t>(n.originalPress.count());
            seed ^= static_cast<uint64_t>((n.pitch + 11) * 811 + (n.trackIndex + 13) * 313);
            const double randomUnit = unitRandom(seed ^ 0x56454cULL);
            int delta = static_cast<int>(std::llround((randomUnit * 2.0 - 1.0) * advanced.VELOCITY_VARIATION));
            const bool melody = melodyPresses.count(n.press) != 0;
            const bool chordMember = onsetSize[n.press] > 1;

            if (advanced.VELOCITY_HUMANIZER_MODE == "MELODY_FOCUS") {
                if (melody) delta += 8;
                else if (chordMember) delta -= 3;
            }
            else if (advanced.VELOCITY_HUMANIZER_MODE == "CHORD_FOCUS") {
                if (chordMember) delta += 4;
                if (melody) delta += 1;
            }
            else { // BALANCED
                if (melody) delta += 3;
                else if (chordMember) delta -= 1;
            }
            n.press->velocity = std::clamp(n.press->velocity + delta, 1, 127);
        }
    }

    if (optimizerDroppedCount > 0) {
        std::unordered_set<NoteEvent*> droppedEvents;
        for (const auto& n : notes) {
            if (n.dropped) {
                droppedEvents.insert(n.press);
                droppedEvents.insert(n.release);
            }
        }
        note_buffer.erase(std::remove_if(note_buffer.begin(), note_buffer.end(), [&](NoteEvent* event) {
            return droppedEvents.count(event) != 0;
        }), note_buffer.end());
    }

    // Humanization may have moved both Note On and Note Off timestamps.
    std::stable_sort(note_buffer.begin(), note_buffer.end(),
        [](const NoteEvent* a, const NoteEvent* b) {
            if (a->time != b->time)
                return a->time < b->time;
            return a->action == EventType::Release && b->action == EventType::Press;
        });
}

void VirtualPianoPlayer::apply_repeated_note_gap() {
    const int repeatedGapMs = midi::Config::getInstance().playback.REPEATED_NOTE_GAP_MS;
    if (repeatedGapMs <= 0)
        return;

    const auto desiredGap = std::chrono::milliseconds(repeatedGapMs);
    const auto minimumNoteLength = std::chrono::milliseconds(1);

    // Group by note name because press_key()/release_key() track the held state
    // by the same note identity.  Humanization has already finalized every Note
    // On timestamp, so the gap is measured against the actual upcoming press.
    std::unordered_map<std::string, std::vector<NoteEvent*>> eventsByNote;
    for (auto* event : note_buffer) {
        if (!event->isSustain)
            eventsByNote[std::string(event->note)].push_back(event);
    }

    const auto handlingMode = midi::Config::getInstance().playback.noteHandlingMode;
    for (auto& [note, events] : eventsByNote) {
        std::vector<NoteEvent*> activePresses;
        std::unordered_map<NoteEvent*, NoteEvent*> releaseForPress;

        std::stable_sort(events.begin(), events.end(),
            [](const NoteEvent* a, const NoteEvent* b) {
                if (a->time != b->time)
                    return a->time < b->time;
                return a->action == EventType::Release && b->action == EventType::Press;
            });

        for (auto* event : events) {
            if (event->action == EventType::Press) {
                activePresses.push_back(event);
                continue;
            }
            if (activePresses.empty())
                continue;

            size_t pressIndex = 0;
            if (handlingMode == midi::NoteHandlingMode::LIFO)
                pressIndex = activePresses.size() - 1;

            NoteEvent* matchedPress = activePresses[pressIndex];
            releaseForPress[matchedPress] = event;
            activePresses.erase(activePresses.begin() + static_cast<std::ptrdiff_t>(pressIndex));
        }

        std::vector<NoteEvent*> presses;
        for (auto* event : events) {
            if (event->action == EventType::Press)
                presses.push_back(event);
        }

        for (size_t i = 0; i + 1 < presses.size(); ++i) {
            NoteEvent* currentPress = presses[i];
            NoteEvent* nextPress = presses[i + 1];
            auto releaseIt = releaseForPress.find(currentPress);
            if (releaseIt == releaseForPress.end())
                continue;

            NoteEvent* currentRelease = releaseIt->second;
            auto targetRelease = nextPress->time - desiredGap;
            const auto earliestRelease = currentPress->time + minimumNoteLength;
            if (targetRelease < earliestRelease)
                targetRelease = earliestRelease;

            if (targetRelease < nextPress->time && targetRelease < currentRelease->time)
                currentRelease->time = targetRelease;
        }
    }
}
void VirtualPianoPlayer::play_notes() {
    prepare_event_queue();
    // Enable MMCSS for low-latency pro audio.
    DWORD taskIndex = 0;
    HANDLE mmcss_handle = AvSetMmThreadCharacteristics(L"Pro Audio", &taskIndex);
    if (mmcss_handle)
        AvSetMmThreadPriority(mmcss_handle, AVRT_PRIORITY_CRITICAL);

    if (!playback_started.load(std::memory_order_acquire)) {
        playback_started.store(true, std::memory_order_release);
        unsigned long long now_tsc = __rdtsc();
        playback_start_time = now_tsc;
        last_resume_tsc = now_tsc;
    }
    size_t buffer_size = note_buffer.size();
    size_t current_index = buffer_index.load(std::memory_order_acquire);
    if (midi::Config::getInstance().auto_transpose.ENABLED &&
        [this]() { 
            int suggestedTransposition = toggle_transpose_adjustment();
            int diff = suggestedTransposition - currentTransposition;

            if (diff) {
                std::cout << "Suggested Transposition: " << suggestedTransposition << "\n[Transpose] Adjusting by " << diff << " steps.\n";

                [&]() -> bool { 
                    auto& cfg = midi::Config::getInstance().auto_transpose;
                    WORD scanCode = MapVirtualKey(stringToVK(diff > 0 ? cfg.TRANSPOSE_UP_KEY : cfg.TRANSPOSE_DOWN_KEY), MAPVK_VK_TO_VSC);
                    int steps = std::abs(diff);
                    // sleeping before arrowsend fixes the off by 1 error
                    for (int i = 0; i < steps; ++i, Sleep(50) , arrowsend(scanCode, true));
                    return (currentTransposition = suggestedTransposition) || true; 
                    }();
                return true;
            }
            return false;
        }());
    while (!should_stop.load(std::memory_order_acquire)) {
        auto current_time = get_adjusted_time();

        // Process any pending command events
        if (WaitForSingleObject(command_event, 0) == WAIT_OBJECT_0) {
            auto new_state = playback_control.processCommand({ current_time, current_index, false }, current_speed, buffer_size);
            if (new_state.needs_reset) {
                current_index = find_next_event_index(new_state.position);
                buffer_index.store(current_index, std::memory_order_release);
                total_adjusted_time = new_state.position;
                last_resume_tsc = __rdtsc();
            }
            ResetEvent(command_event);
        }

        // If paused or at end, wait until resumed or commanded
        if (paused.load(std::memory_order_acquire) || current_index >= buffer_size) {
            std::unique_lock<std::mutex> lock(playback_cv_mutex);
            playback_cv.wait_for(lock, std::chrono::milliseconds(5), [this]() {
                return !paused.load() || should_stop.load() || (WaitForSingleObject(command_event, 0) == WAIT_OBJECT_0);
                });
            continue;
        }

        auto next_event_time = note_buffer[current_index]->time;
        current_time = get_adjusted_time();
        if (next_event_time > current_time) {
            auto wait_duration = next_event_time - current_time;
            std::unique_lock<std::mutex> lock(playback_cv_mutex);
            playback_cv.wait_for(lock, wait_duration, [this]() {
                return paused.load() || (WaitForSingleObject(command_event, 0) == WAIT_OBJECT_0) || should_stop.load();
                });
            continue;
        }
        // Process all events that are due
        current_time = get_adjusted_time();
        std::vector<NoteEvent*> batch;
        while (current_index < buffer_size && note_buffer[current_index]->time <= current_time) {
            batch.push_back(note_buffer[current_index]);
            ++current_index;
        }
        buffer_index.store(current_index, std::memory_order_release);

        if (!batch.empty()) {
            auto fut = processing_pool.enqueue([this, batch = std::move(batch)]() -> size_t {
                // The queue is already chronological, with releases before
                // attacks only at equal timestamps. A late scheduler wake can
                // batch a complete short note: moving its release ahead of its
                // earlier attack leaves the output held indefinitely.
                for (auto* e : batch)
                    execute_note_event(*e);
                return batch.size();
                });
            fut.get();
            // Also release malformed/unmatched source notes and pedal state at
            // the actual end of playback, after the final scheduled event.
            if (current_index == buffer_size)
                release_all_keys();
        }
    }

    if (mmcss_handle)
        AvRevertMmThreadCharacteristics(mmcss_handle);
}
size_t VirtualPianoPlayer::find_next_event_index(const std::chrono::nanoseconds& target_time) {
    auto it = std::lower_bound(note_buffer.begin(), note_buffer.end(), target_time,
        [](const NoteEvent* e, const std::chrono::nanoseconds& t) {
            return e->time < t;
        });
    return std::distance(note_buffer.begin(), it);
}

void VirtualPianoPlayer::toggleSustainMode() {
    switch (currentSustainMode) {
    case SustainMode::IG:
        currentSustainMode = SustainMode::SPACE_DOWN;
        std::cout << "[SUSTAIN] DOWN cutoff=" << g_sustainCutoff << "\n";
        break;

    case SustainMode::SPACE_DOWN:
        currentSustainMode = SustainMode::SPACE_UP;
        std::cout << "[SUSTAIN] UP (inverted) cutoff=" << g_sustainCutoff << "\n";
        break;

    case SustainMode::SPACE_UP:
        currentSustainMode = SustainMode::IG;
        std::cout << "[SUSTAIN] IGNORE\n";
        if (isSustainPressed) {
            releaseKey(sustain_key_code);
            isSustainPressed = false;
        }
        break;
    }
}

void VirtualPianoPlayer::release_all_keys() {
    // MidiConnect messages are taps, not held numpad keys, so explicitly
    // emit note-off messages for any protocol notes still considered down.
    MidiConnectReleasePlaybackNotes();
    if (isSustainPressed) {
        releaseKey(sustain_key_code);
        isSustainPressed = false;
    }
    const auto& mappings = (eightyEightKeyModeActive ? full_key_mappings : limited_key_mappings);
    for (const auto& [note, key] : mappings)
        KeyPress(key, false);
    for (auto& [n, state] : pressed_keys)
        state.store(false, std::memory_order_relaxed);
    releaseKey(VK_MENU);
    releaseKey(VK_CONTROL);
}

void VirtualPianoPlayer::reset_volume() {
    int diff = midi::Config::getInstance().volume.INITIAL_VOLUME - current_volume.load(std::memory_order_relaxed);
    int steps = std::abs(diff) / midi::Config::getInstance().volume.VOLUME_STEP;
    WORD sc = (diff > 0) ? volume_up_key_code : volume_down_key_code;
    for (int i = 0; i < steps; ++i)
        arrowsend(sc, true);
    current_volume.store(midi::Config::getInstance().volume.INITIAL_VOLUME, std::memory_order_relaxed);
}
void VirtualPianoPlayer::restart_song() {
    try {
        if (isSustainPressed) {
            releaseKey(sustain_key_code);
            isSustainPressed = false;
        }
        should_stop.store(true, std::memory_order_release);
        signalPlayback();
        if (playback_thread && playback_thread->joinable()) {
            playback_thread->join();
        }
        processing_pool.clear_tasks();
        playback_started.store(false, std::memory_order_release);
        paused.store(false, std::memory_order_release);
        constexpr auto initialBuffer = std::chrono::milliseconds(50);
        total_adjusted_time = -initialBuffer;
        current_speed = 1.0;
        buffer_index.store(0, std::memory_order_release);
        release_all_keys();
        unsigned long long now_tsc = __rdtsc();
        playback_start_time = now_tsc;
        last_resume_tsc = now_tsc;
        should_stop.store(false, std::memory_order_release);
        playback_thread = std::make_unique<std::jthread>(&VirtualPianoPlayer::play_notes, this);
        std::cout << "[RESTART] Done.\n";
    }
    catch (const std::exception& e) {
        std::cerr << "[RESTART] Error: " << e.what() << "\n";
    }
}
void VirtualPianoPlayer::KeyPress(std::string_view key, bool press) {
    std::string keyStr(key);
    auto it = g_keyCache.find(keyStr);
    if (it == g_keyCache.end()) {
        KeySequence seq = computeKeySequence(keyStr);
        it = g_keyCache.emplace(std::move(keyStr), std::move(seq)).first;
    }
    const auto& seq = it->second;
    const auto& events = press ? seq.events_press : seq.events_release;
    if (!events.empty()) {
        NtUserSendInputCall(static_cast<UINT>(events.size()),
            const_cast<INPUT*>(events.data()),
            sizeof(INPUT));
    }
}

int VirtualPianoPlayer::stringToVK(std::string_view keyName) {
    static const std::unordered_map<std::string, int> keyMap = {
        {"ENTER", VK_RETURN}, {"ESC", VK_ESCAPE}, {"SPACE", VK_SPACE}, {"UP", VK_UP},
        {"DOWN", VK_DOWN}, {"LEFT", VK_LEFT}, {"RIGHT", VK_RIGHT}, {"CAPS", VK_CAPITAL},
        {"SHIFT", VK_SHIFT}, {"CTRL", VK_CONTROL}, {"ALT", VK_MENU}, {"TAB", VK_TAB},
        {"F1", VK_F1}, {"F2", VK_F2}, {"F3", VK_F3}, {"F4", VK_F4}, {"F5", VK_F5},
        {"F6", VK_F6}, {"F7", VK_F7}, {"F8", VK_F8}, {"F9", VK_F9}, {"F10", VK_F10},
        {"F11", VK_F11}, {"F12", VK_F12}, {"PAUSE", VK_PAUSE}, {"BACK", VK_BACK},
        {"DELETE", VK_DELETE}, {"HOME", VK_HOME}, {"END", VK_END}, {"INSERT", VK_INSERT},
        {"PGUP", VK_PRIOR}, {"PGDN", VK_NEXT}, {"NUMLOCK", VK_NUMLOCK}, {"SCROLL", VK_SCROLL},
        {"PRTSC", VK_SNAPSHOT}, {"APPS", VK_APPS},
        {"VOLUME_MUTE", VK_VOLUME_MUTE}, {"VOLUME_DOWN", VK_VOLUME_DOWN},
        {"VOLUME_UP", VK_VOLUME_UP}, {"MEDIA_NEXT", VK_MEDIA_NEXT_TRACK},
        {"MEDIA_PREV", VK_MEDIA_PREV_TRACK}, {"MEDIA_PLAY", VK_MEDIA_PLAY_PAUSE}
    };
    std::string upper;
    upper.reserve(keyName.size());
    for (char c : keyName)
        upper.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    if (upper.rfind("VK_", 0) == 0)
        upper.erase(0, 3);
    else if (upper.rfind("VK", 0) == 0)
        upper.erase(0, 2);
    auto it = keyMap.find(upper);
    if (it != keyMap.end())
        return it->second;
    if (upper.size() == 1) {
        char c = upper[0];
        if (std::isalnum(static_cast<unsigned char>(c))) {
            SHORT vk = VkKeyScanA(c);
            if (vk != -1)
                return LOBYTE(vk);
        }
    }
    try {
        int vkCode = std::stoi(upper);
        if (vkCode >= 0 && vkCode <= 255)
            return vkCode;
    }
    catch (...) {}
    throw std::runtime_error("Cannot map key '" + std::string(keyName) + "' to a VK code");
}

WORD VirtualPianoPlayer::vkToScanCode(int vk) {
    return static_cast<WORD>(MapVirtualKey(vk, MAPVK_VK_TO_VSC));
}

void VirtualPianoPlayer::sendVirtualKey(WORD vk, bool press) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = static_cast<WORD>(MapVirtualKey(vk, MAPVK_VK_TO_VSC));
    if (!press)
        in.ki.dwFlags |= KEYEVENTF_KEYUP;
    NtUserSendInputCall(1, &in, sizeof(INPUT));
}

void VirtualPianoPlayer::pressKey(WORD vk) {
    sendVirtualKey(vk, true);
}

void VirtualPianoPlayer::releaseKey(WORD vk) {
    sendVirtualKey(vk, false);
}

void VirtualPianoPlayer::press_key(std::string_view note) noexcept {
    std::string actual = ENABLE_OUT_OF_RANGE_TRANSPOSE ? transpose_note(note) : std::string(note);
    const std::string& key = (eightyEightKeyModeActive ? full_key_mappings[actual] : limited_key_mappings[actual]);
    if (!key.empty()) {
        if (!pressed_keys[actual].exchange(true, std::memory_order_relaxed))
            KeyPress(key, true);
        else {
            KeyPress(key, false);
            KeyPress(key, true);
        }
    }
}

void VirtualPianoPlayer::release_key(std::string_view note) noexcept {
    // Use the same resolved note identity as press_key(), including optional
    // out-of-range folding, for both the output mapping and held-state entry.
    std::string actual = ENABLE_OUT_OF_RANGE_TRANSPOSE ? transpose_note(note) : std::string(note);
    const std::string& key = (eightyEightKeyModeActive ? full_key_mappings[actual]
        : limited_key_mappings[actual]);
    if (!key.empty() && pressed_keys[actual].exchange(false, std::memory_order_relaxed))
        KeyPress(key, false);
}

std::string VirtualPianoPlayer::transpose_note(std::string_view note) {
    int midi_n = note_name_to_midi(note);
    int transposed = (midi_n < 36) ? 36 + (midi_n % 12)
        : (midi_n > 96) ? 96 - (11 - (midi_n % 12))
        : midi_n;
    if (transposed > midi_n + 24)
        transposed = midi_n + 24;
    else if (transposed < midi_n - 24)
        transposed = midi_n - 24;
    return get_note_name(transposed);
}

int VirtualPianoPlayer::note_name_to_midi(std::string_view note_name) {
    static constexpr const char* NAMES[12] = { "C","C#","D","D#","E","F",
                                               "F#","G","G#","A","A#","B" };
    if (note_name.size() < 2)
        return 60;
    int octave = note_name.back() - '0';
    std::string_view pitch = note_name.substr(0, note_name.size() - 1);
    int idx = 0;
    for (int i = 0; i < 12; ++i) {
        if (pitch == NAMES[i]) { idx = i; break; }
    }
    return (octave + 1) * 12 + idx;
}

std::string VirtualPianoPlayer::get_note_name(int midi_note) {
    static constexpr const char* NAMES[12] = { "C","C#","D","D#","E","F",
                                               "F#","G","G#","A","A#","B" };
    int octave = (midi_note / 12) - 1;
    int pitch = midi_note % 12;
    if (pitch < 0 || pitch > 11)
        return "Unknown";
    return std::string(NAMES[pitch]) + std::to_string(octave);
}

std::string VirtualPianoPlayer::getVelocityCurveName(midi::VelocityCurveType curveType) {
    using VT = midi::VelocityCurveType;
    switch (curveType) {
    case VT::LinearCoarse:       return "Linear Coarse";
    case VT::LinearFine:         return "Linear Fine";
    case VT::ImprovedLowVolume:  return "Improved Low Volume";
    case VT::Logarithmic:        return "Logarithmic";
    case VT::Exponential:        return "Exponential";
    default:                     return "Unknown";
    }
}

void VirtualPianoPlayer::setVelocityCurveIndex(size_t index) {
    auto& cfg = midi::Config::getInstance();
    size_t mx = 4 + cfg.playback.customVelocityCurves.size();
    currentVelocityCurveIndex = std::min(index, mx);
}

int VirtualPianoPlayer::getVelocityStep(int targetVelocity) const {
    static constexpr std::array<int, 32> builtinCurves[5] = {
        {4,8,12,16,20,24,28,32,36,40,44,48,52,56,60,64,68,72,76,80,84,88,92,96,100,104,108,112,116,120,124,127},
        {2,6,10,14,18,22,26,30,34,38,42,46,50,54,58,62,66,70,74,78,82,86,90,94,98,102,106,110,114,118,122,127},
        {1,3,5,7,10,13,16,20,24,29,34,40,46,53,60,68,76,85,94,104,114,120,123,127,127,127,127,127,127,127,127,127},
        {1,2,3,5,7,10,14,19,25,32,40,49,60,72,85,99,115,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127},
        {1,2,4,8,16,24,32,40,48,56,64,72,80,88,96,104,110,115,120,124,126,127,127,127,127,127,127,127,127,127,127,127}
    };
    const auto& config = midi::Config::getInstance();
    // A custom curve can be deleted while selected; fall back safely.
    const size_t index = currentVelocityCurveIndex < 5 + config.playback.customVelocityCurves.size()
        ? currentVelocityCurveIndex : 0;
    const auto& velocityTable = (index < 5)
        ? builtinCurves[index]
        : config.playback.customVelocityCurves[index - 5].velocityValues;
    int idx = 0;
    while (idx < 32 && velocityTable[idx] < targetVelocity)
        ++idx;
    return std::min(idx, 31);
}

std::string VirtualPianoPlayer::getVelocityKey(int targetVelocity) {
    static constexpr char velocityKeys[] = "1234567890qwertyuiopasdfghjklzxc";
    return std::string(1, velocityKeys[getVelocityStep(targetVelocity)]);
}

int VirtualPianoPlayer::getMidiConnectVelocity(int velocity) const {
    if (!enable_velocity_keypress.load(std::memory_order_relaxed))
        return std::clamp(velocity, 1, 127);
    // Curves contain INPUT thresholds for the 32 keyboard velocity steps.
    // Convert the selected step to the corresponding MIDI level; returning
    // the threshold itself would cancel the curve's effect.
    return std::min(127, (getVelocityStep(velocity) + 1) * 4);
}

void VirtualPianoPlayer::toggle_88_key_mode() {
    eightyEightKeyModeActive = !eightyEightKeyModeActive;
    std::cout << "[88-KEY MODE] " << (eightyEightKeyModeActive ? "Enabled" : "Disabled") << "\n";
}

void VirtualPianoPlayer::toggle_volume_adjustment() {
    bool newVal = !enable_volume_adjustment.load(std::memory_order_relaxed);
    enable_volume_adjustment.store(newVal, std::memory_order_relaxed);
    if (newVal) {
        max_volume = midi::Config::getInstance().volume.MAX_VOLUME;
        precompute_volume_adjustments();
        calibrate_volume();
        std::cout << "[AUTOVOL] On. Initial=" << midi::Config::getInstance().volume.INITIAL_VOLUME
            << "% Step=" << midi::Config::getInstance().volume.VOLUME_STEP
            << "% Max=" << midi::Config::getInstance().volume.MAX_VOLUME << "%\n";
    }
    else {
        std::cout << "[AUTOVOL] Off.\n";
    }
}

void VirtualPianoPlayer::toggle_velocity_keypress() {
    bool newVal = !enable_velocity_keypress.load(std::memory_order_relaxed);
    enable_velocity_keypress.store(newVal, std::memory_order_relaxed);
    std::cout << "[VELOCITY KEY] " << (newVal ? "Enabled" : "Disabled") << "\n";
    if (newVal)
        std::cout << "[WARNING] ALT+key combos in use; ensure no conflicting overlays.\n";
}

void VirtualPianoPlayer::precompute_volume_adjustments() {
    int currMaxVol = max_volume.load(std::memory_order_relaxed);
    for (int v = 0; v < 128; ++v) {
        double ratio = static_cast<double>(v) / 127.0;
        int tv = static_cast<int>(ratio * currMaxVol);
        int mn = std::min(midi::Config::getInstance().volume.MIN_VOLUME, currMaxVol);
        int mx = std::max(midi::Config::getInstance().volume.MIN_VOLUME, currMaxVol);
        tv = std::clamp(tv, mn, mx);
        tv = ((tv + 5) / 10) * 10;
        volume_lookup[v] = tv;
    }
}
void VirtualPianoPlayer::calibrate_volume() {
    auto& vc = midi::Config::getInstance().volume;

    for (int i = 0; i < 50; ++i) { arrowsend(volume_down_key_code, true); for (volatile int j = 0; j < 8000; ++j) {} }
    double cf = vc.INITIAL_VOLUME > 150 ? 1.1 : 1.0;
    int steps = ceil(((vc.INITIAL_VOLUME - vc.MIN_VOLUME) / vc.VOLUME_STEP) * cf);
    for (int i = 0; i < steps; ++i) {
        arrowsend(volume_up_key_code, true);
        for (volatile int j = 0; j < (8000 + (i > 10 ? (i - 10) * 300 : 0)); ++j) {}
    }

    current_volume.store(vc.INITIAL_VOLUME, std::memory_order_relaxed);
}
void VirtualPianoPlayer::AdjustVolumeBasedOnVelocity(int velocity) noexcept {
    if (velocity < 0 || velocity >= static_cast<int>(volume_lookup.size()))
        return;
    int target_vol = volume_lookup[velocity];
    int current_vol = current_volume.load(std::memory_order_relaxed);
    int diff = target_vol - current_vol;
    int step_size = midi::Config::getInstance().volume.VOLUME_STEP;
    if (std::abs(diff) >= step_size) {
        WORD sc = (diff > 0) ? volume_up_key_code : volume_down_key_code;
        int steps = std::abs(diff) / step_size;
        for (int i = 0; i < steps; ++i)
            arrowsend(sc, true);
        current_volume.store(target_vol, std::memory_order_relaxed);
    }
}

void VirtualPianoPlayer::toggle_out_of_range_transpose() {
    ENABLE_OUT_OF_RANGE_TRANSPOSE = !ENABLE_OUT_OF_RANGE_TRANSPOSE;
    std::cout << "[TRANSPOSE] " << (ENABLE_OUT_OF_RANGE_TRANSPOSE ? "Enabled" : "Disabled") << "\n";
}

int VirtualPianoPlayer::toggle_transpose_adjustment() {
    auto [notes, durations] = transposeEngine.extractNotesAndDurations(midi_file);
    if (notes.empty()) {
        std::cout << "[TRANSPOSE] No notes.\n";
        return 0;
    }
    std::string key = transposeEngine.estimateKey(notes, durations);
    std::string genre = transposeEngine.detectGenre(midi_file);
    std::cout << "Detected key: " << key << "\nDetected genre: " << genre << "\n";
    return transposeEngine.findBestTranspose(notes, durations, key, genre);
}

std::string getTrackName(const MidiTrack& track) {
    if (!track.name.empty())
        return track.name;
    for (const auto& evt : track.events) {
        if (evt.status == 0xFF && evt.data1 == 0x03 && !evt.metaData.empty())
            return std::string(evt.metaData.begin(), evt.metaData.end());
    }
    return "(no name)";
}

double computeDrumConfidence(const MidiTrack& track) {
    double confidence = 0.0;
    std::string trackName = track.name;
    if (trackName.empty()) {
        for (const auto& evt : track.events) {
            if (evt.status == 0xFF && evt.data1 == 0x03 && !evt.metaData.empty()) {
                trackName = std::string(evt.metaData.begin(), evt.metaData.end());
                break;
            }
        }
    }
    if (!trackName.empty()) {
        std::string lowerName = trackName;
        std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(), ::tolower);
        const std::vector<std::string> drumKeywords = {
            "drum", "drums", "ezdrummer", "addictive drums",
            "superior drummer", "bfd", "drum kit", "drumkit", "percussion"
        };
        for (const auto& keyword : drumKeywords) {
            if (lowerName.find(keyword) != std::string::npos) {
                confidence += 1.0;
                break;
            }
        }
    }
    int totalNotes = 0, minPitch = INT_MAX, maxPitch = 0, sumPitch = 0;
    std::unordered_map<int, int> pitchHistogram;
    std::set<int> channels;
    int noteOnCount = 0, noteOffCount = 0;
    uint32_t firstTick = UINT_MAX, lastTick = 0;
    for (const auto& evt : track.events) {
        uint8_t status = evt.status;
        if ((status & 0xF0) == 0x90 || (status & 0xF0) == 0x80) {
            ++totalNotes;
            if ((status & 0xF0) == 0x90)
                ++noteOnCount;
            else
                ++noteOffCount;
            int pitch = evt.data1;
            sumPitch += pitch;
            pitchHistogram[pitch]++;
            firstTick = std::min(firstTick, evt.absoluteTick);
            lastTick = std::max(lastTick, evt.absoluteTick);
            channels.insert(status & 0x0F);
            minPitch = std::min(minPitch, pitch);
            maxPitch = std::max(maxPitch, pitch);
        }
    }
    if (totalNotes == 0)
        return confidence;
    double noteOffRatio = static_cast<double>(noteOffCount) / totalNotes;
    confidence += (noteOffRatio < 0.1 ? 0.1 : (noteOffRatio > 0.3 ? -0.1 : 0.0));
    int range = maxPitch - minPitch;
    confidence += (range < 20 ? 0.3 : (range < 30 ? 0.2 : 0.0));
    int maxCount = 0;
    for (const auto& p : pitchHistogram)
        maxCount = std::max(maxCount, p.second);
    double dominantRatio = static_cast<double>(maxCount) / totalNotes;
    confidence += (dominantRatio > 0.7 ? 0.2 : (dominantRatio > 0.5 ? 0.1 : 0.0));
    double avgPitch = static_cast<double>(sumPitch) / totalNotes;
    if (avgPitch >= 35 && avgPitch <= 81)
        confidence += 0.1;
    if (channels.size() == 1 && *channels.begin() == 9)
        confidence += 0.5;
    if (lastTick > firstTick) {
        double density = static_cast<double>(totalNotes) / (lastTick - firstTick + 1);
        if (density > 0.03) confidence += 0.05;
        if (density > 0.05) confidence += 0.05;
        if (density > 0.1)  confidence += 0.05;
    }
    std::vector<int> velocities;
    for (const auto& evt : track.events) {
        if (((evt.status & 0xF0) == 0x90) && evt.data2 > 0)
            velocities.push_back(evt.data2);
    }
    if (!velocities.empty()) {
        double sumVel = 0.0;
        for (int v : velocities)
            sumVel += v;
        double meanVel = sumVel / velocities.size();
        double variance = 0.0;
        for (int v : velocities)
            variance += (v - meanVel) * (v - meanVel);
        variance /= velocities.size();
        if (std::sqrt(variance) < 10)
            confidence += 0.05;
    }
    return confidence;
}

void VirtualPianoPlayer::process_tracks(const MidiFile& mid) {
    note_events.clear();
    tempo_changes.clear();
    timeSignatures.clear();
    string_storage.clear();
    bool smpte = (mid.division & 0x8000) != 0;
    struct TempoPoint { uint64_t tick; uint64_t tempo; };
    std::vector<TempoPoint> tempo_points;
    if (!smpte)
        tempo_points.push_back({ 0, 500000ULL });
    bool filterDrums = midi::Config::getInstance().midi.FILTER_DRUMS;
    if (filterDrums) {
        drum_flags.clear();
        drum_flags.resize(mid.tracks.size(), false);
        for (size_t i = 0; i < mid.tracks.size(); ++i) {
            double conf = computeDrumConfidence(mid.tracks[i]);
            double clampedConf = (conf > 1.0 ? 1.0 : conf);
            double threshold = (!getTrackName(mid.tracks[i]).empty() ? 0.8 : 0.9);
            if (clampedConf >= threshold) {
                drum_flags[i] = true;
                std::string trackName = getTrackName(mid.tracks[i]);
                std::cout << "[DRUMS] Track #" << i << " \"" << trackName
                    << "\" flagged as drums (confidence: " << std::fixed << std::setprecision(1)
                    << clampedConf * 100 << "%, raw: " << conf << ")\n";
            }
        }
    }
    std::chrono::nanoseconds current_time_ns(0);
    std::vector<std::tuple<uint64_t, int, MidiEvent>> all_events;
    all_events.reserve(100000);
    for (int trackIndex = 0; trackIndex < static_cast<int>(mid.tracks.size()); ++trackIndex) {
        for (auto& evt : mid.tracks[trackIndex].events)
            all_events.push_back({ evt.absoluteTick, trackIndex, evt });
    }
    std::sort(all_events.begin(), all_events.end(),
        [](auto& a, auto& b) { return std::get<0>(a) < std::get<0>(b); });
    size_t totalEvents = all_events.size();
    string_storage.reserve(totalEvents * 3);
    std::unordered_map<int, std::unordered_map<int, std::vector<std::chrono::nanoseconds>>> active_notes;
    auto tick2ns = [&](uint64_t st, uint64_t en) -> std::chrono::nanoseconds {
        if (smpte) {
            int8_t fps_val = static_cast<int8_t>(mid.division >> 8);
            int fps = -fps_val;
            uint8_t tpf = static_cast<uint8_t>(mid.division & 0xFF);
            uint64_t nspt = 1000000000ULL / (fps * tpf);
            return std::chrono::nanoseconds((en - st) * nspt);
        }
        else {
            std::chrono::nanoseconds total_ns(0);
            size_t tempo_idx = 0;
            while (tempo_idx < tempo_points.size() - 1 && tempo_points[tempo_idx + 1].tick <= st)
                ++tempo_idx;
            uint64_t current_tick = st;
            while (current_tick < en) {
                uint64_t nxt = (tempo_idx < tempo_points.size() - 1 ? tempo_points[tempo_idx + 1].tick : en);
                uint64_t seg = std::min(en - current_tick, nxt - current_tick);
                uint64_t nspt = (tempo_points[tempo_idx].tempo * 1000ULL) / mid.division;
                total_ns += std::chrono::nanoseconds(seg * nspt);
                current_tick += seg;
                if (current_tick >= nxt && tempo_idx < tempo_points.size() - 1)
                    ++tempo_idx;
            }
            return total_ns;
        }
        };
    auto close_active_notes = [&](std::chrono::nanoseconds ctime) {
        using NH = midi::NoteHandlingMode;
        if (midi::Config::getInstance().playback.noteHandlingMode == NH::NoHandling) {
            active_notes.clear();
            return;
        }
        for (auto& [ch, notemap] : active_notes) {
            for (auto& [note, starts] : notemap) {
                while (!starts.empty()) {
                    add_note_event(ctime, "C0", EventType::Release, 0, -1);
                    if (midi::Config::getInstance().playback.noteHandlingMode == NH::LIFO)
                        starts.pop_back();
                    else
                        starts.erase(starts.begin());
                }
            }
        }
        active_notes.clear();
        };
    uint64_t current_tick = 0;
    for (auto& [tick, trackIdx, evt] : all_events) {
        auto delta_ns = tick2ns(current_tick, tick);
        current_time_ns += delta_ns;
        current_tick = tick;
        if (evt.status == 0xFF && evt.data1 == 0x51 && evt.metaData.size() == 3) {
            uint32_t tempo_val = (static_cast<uint8_t>(evt.metaData[0]) << 16)
                | (static_cast<uint8_t>(evt.metaData[1]) << 8)
                | (static_cast<uint8_t>(evt.metaData[2]));
            if (!smpte)
                tempo_points.push_back({ tick, tempo_val });
            tempo_changes.push_back({ static_cast<double>(tick), static_cast<double>(tempo_val) });
        }
        else if (evt.status == 0xFF && evt.data1 == 0x58 && evt.metaData.size() == 4) {
            TimeSignature ts;
            ts.tick = tick;
            ts.numerator = evt.metaData[0];
            ts.denominator = static_cast<uint8_t>(1 << evt.metaData[1]);
            ts.clocksPerClick = evt.metaData[2];
            ts.thirtySecondNotesPerQuarter = evt.metaData[3];
            timeSignatures.push_back(ts);
        }
        else if ((evt.status & 0xF0) == 0xB0 && evt.data1 == 64) {
            add_sustain_event(current_time_ns, evt.status & 0x0F, evt.data2, trackIdx);
        }
        else if ((evt.status & 0xF0) == 0x90 || (evt.status & 0xF0) == 0x80) {
            int note = evt.data1;
            int channel = evt.status & 0x0F;
            int velocity = evt.data2;
            if ((evt.status & 0xF0) == 0x90 && velocity > 0)
                handle_note_on(current_time_ns, channel, note, velocity, trackIdx, active_notes);
            else
                handle_note_off(current_time_ns, channel, note, velocity, trackIdx, active_notes);
        }
    }
    close_active_notes(current_time_ns);
    std::stable_sort(note_events.begin(), note_events.end(),
        [](const RawNoteEvent& a, const RawNoteEvent& b) { return a.time < b.time; });
}

void VirtualPianoPlayer::handle_note_off(std::chrono::nanoseconds ctime, int ch, int note, int vel, int trackIndex,
    std::unordered_map<int, std::unordered_map<int, std::vector<std::chrono::nanoseconds>>>& active_notes)
{
    std::string nn = get_note_name(note);
    using NH = midi::NoteHandlingMode;
    auto mode = midi::Config::getInstance().playback.noteHandlingMode;
    if (mode == NH::NoHandling) {
        string_storage.push_back(nn);
        string_storage.push_back("release");
        note_events.push_back({ ctime,
            std::string_view(string_storage[string_storage.size() - 2]),
            EventType::Release,
            vel, trackIndex });
        return;
    }
    auto itCh = active_notes.find(ch);
    if (itCh != active_notes.end()) {
        auto& noteMap = itCh->second;
        auto itN = noteMap.find(note);
        if (itN != noteMap.end() && !itN->second.empty()) {
            string_storage.push_back(nn);
            string_storage.push_back("release");
            note_events.push_back({ ctime,
                std::string_view(string_storage[string_storage.size() - 2]),
                EventType::Release,
                vel, trackIndex });
            if (mode == NH::LIFO)
                itN->second.pop_back();
            else
                itN->second.erase(itN->second.begin());
        }
    }
}

void VirtualPianoPlayer::handle_note_on(std::chrono::nanoseconds ctime, int ch, int note, int vel, int trackIndex,
    std::unordered_map<int, std::unordered_map<int, std::vector<std::chrono::nanoseconds>>>& active_notes)
{
    std::string nm = get_note_name(note);
    active_notes[ch][note].push_back(ctime);
    string_storage.push_back(nm);
    string_storage.push_back("press");
    note_events.push_back({ ctime,
        std::string_view(string_storage[string_storage.size() - 2]),
        EventType::Press,
        vel, trackIndex });
}

void VirtualPianoPlayer::add_sustain_event(std::chrono::nanoseconds time, int channel, int sustainValue, int trackIndex) {
    string_storage.push_back("sustain");
    EventType et = (sustainValue >= g_sustainCutoff) ? EventType::Press : EventType::Release;
    string_storage.push_back((et == EventType::Press) ? "press" : "release");
    note_events.push_back({ time,
        std::string_view(string_storage[string_storage.size() - 2]),
        et,
        (sustainValue | (channel << 8)), trackIndex });
}

void VirtualPianoPlayer::add_note_event(std::chrono::nanoseconds time, std::string_view note, EventType action, int velocity, int trackIndex) {
    string_storage.push_back(std::string(note));
    string_storage.push_back((action == EventType::Press) ? "press" : "release");
    note_events.push_back({ time,
        std::string_view(string_storage[string_storage.size() - 2]),
        action,
        velocity, trackIndex });
}

void VirtualPianoPlayer::seek_to(std::chrono::nanoseconds position) {
    if (!midiFileSelected.load(std::memory_order_acquire))
        return;

    release_all_keys();
    const auto total = note_buffer.empty() ? std::chrono::nanoseconds::zero() : note_buffer.back()->time;
    position = std::clamp(position, std::chrono::nanoseconds::zero(), total);

    if (!playback_started.load(std::memory_order_acquire) || !playback_thread) {
        total_adjusted_time = position;
        buffer_index.store(find_next_event_index(position), std::memory_order_release);
        last_resume_tsc = __rdtsc();
        return;
    }

    playback_control.requestSeek(position);
    signalPlayback();
}

void VirtualPianoPlayer::reset_playback_basics() {
    // Reset only transport/playback basics. Humanizer, velocity configuration,
    // sustain mode and sustain cutoff deliberately remain untouched.
    if (!paused.load(std::memory_order_acquire))
        toggle_play_pause();

    release_all_keys();
    current_speed = 1.0;
    time_factor = inv_cpu_freq * 1e9 * current_speed;
    currentTransposition = 0;

    for (auto& muted : trackMuted)
        if (muted) muted->store(false, std::memory_order_release);
    for (auto& soloed : trackSoloed)
        if (soloed) soloed->store(false, std::memory_order_release);

    total_adjusted_time = std::chrono::nanoseconds::zero();
    buffer_index.store(0, std::memory_order_release);
    if (midiFileSelected.load(std::memory_order_acquire))
        seek_to(std::chrono::nanoseconds::zero());

    std::cout << "[PLAYBACK] Reset: 0:00, speed 1.00x, transpose +0, mute/solo cleared.\n";
}

void VirtualPianoPlayer::speed_up() {
    adjust_playback_speed(1.1);
}

void VirtualPianoPlayer::slow_down() {
    adjust_playback_speed(1.0 / 1.1);
}

void VirtualPianoPlayer::set_playback_speed(double speed) {
    current_speed = std::clamp(speed, 0.25, 2.0);
    time_factor = inv_cpu_freq * 1e9 * current_speed;
}

void VirtualPianoPlayer::adjust_playback_speed(double factor) {
    unsigned long long now_tsc = __rdtsc();
    if (!playback_started.load(std::memory_order_relaxed)) {
        // If playback hasn’t started, initialize TSC values but don’t adjust time yet
        playback_start_time = now_tsc;
        last_resume_tsc = now_tsc;
    }
    else {
        // Calculate elapsed time at current speed before changing it
        unsigned long long tick_diff = now_tsc - last_resume_tsc;
        double elapsed_seconds = static_cast<double>(tick_diff) * inv_cpu_freq;
        auto elapsed_ns = static_cast<std::chrono::nanoseconds::rep>(
            elapsed_seconds * 1e9 * current_speed + 0.5);
        total_adjusted_time += std::chrono::nanoseconds(elapsed_ns);
        last_resume_tsc = now_tsc;
    }
    // Adjust the playback speed
    current_speed *= factor;
    current_speed = std::clamp(current_speed, 0.25, 2.0);
    if (std::fabs(current_speed - 1.0) < 0.05) {
        current_speed = 1.0; // Snap to normal speed if close
    }
    // Update time_factor to reflect the new speed
    time_factor = inv_cpu_freq * 1e9 * current_speed;
    std::cout << "[SPEED] x" << current_speed << "\n";
}
void VirtualPianoPlayer::arrowsend(WORD sc, bool extended) {
    INPUT in[2] = {};
    in[0].type = INPUT_KEYBOARD;
    in[0].ki.wScan = sc;
    in[0].ki.dwFlags = KEYEVENTF_SCANCODE | (extended ? KEYEVENTF_EXTENDEDKEY : 0);
    in[1].type = INPUT_KEYBOARD;
    in[1].ki.wScan = sc;
    in[1].ki.dwFlags = KEYEVENTF_SCANCODE | KEYEVENTF_KEYUP | (extended ? KEYEVENTF_EXTENDEDKEY : 0);
    NtUserSendInputCall(2, in, sizeof(INPUT));
}
void VirtualPianoPlayer::hotkey_listener() {
    int playPauseVK = stringToVK(midi::Config::getInstance().hotkeys.PLAY_PAUSE_KEY);
    int rewindVK = stringToVK(midi::Config::getInstance().hotkeys.REWIND_KEY);
    int skipVK = stringToVK(midi::Config::getInstance().hotkeys.SKIP_KEY);
    int panicVK = stringToVK(midi::Config::getInstance().hotkeys.PANIC_KEY);

    bool wasPlayPause = false, wasRewind = false, wasSkip = false, wasPanic = false;

    while (!hotkey_stop.load(std::memory_order_acquire)) {
        bool playPauseDown = (GetAsyncKeyState(playPauseVK) & 0x8000) != 0;
        bool rewindDown = (GetAsyncKeyState(rewindVK) & 0x8000) != 0;
        bool skipDown = (GetAsyncKeyState(skipVK) & 0x8000) != 0;
        bool panicDown = (GetAsyncKeyState(panicVK) & 0x8000) != 0;

        if (playPauseDown && !wasPlayPause)
            toggle_play_pause();
        if (rewindDown && !wasRewind)
            rewind(std::chrono::seconds(10));
        if (skipDown && !wasSkip)
            skip(std::chrono::seconds(10));
        if (panicDown && !wasPanic)
            panic();

        wasPlayPause = playPauseDown;
        wasRewind = rewindDown;
        wasSkip = skipDown;
        wasPanic = panicDown;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

void VirtualPianoPlayer::panic() {
    const bool wasPlaying = !paused.exchange(true, std::memory_order_acq_rel);
    if (wasPlaying && playback_started.load(std::memory_order_acquire)) {
        const unsigned long long currentTsc = __rdtsc();
        const unsigned long long tickDiff = currentTsc - last_resume_tsc;
        const double elapsedSeconds = static_cast<double>(tickDiff) * inv_cpu_freq;
        const auto elapsedNs = static_cast<std::chrono::nanoseconds::rep>(
            elapsedSeconds * 1e9 * current_speed + 0.5);
        total_adjusted_time += std::chrono::nanoseconds(elapsedNs);
    }
    release_all_keys();
    g_panicSerial.fetch_add(1, std::memory_order_acq_rel);
    signalPlayback();
    std::cout << "[PANIC] Released all notes and paused playback. MIDI++ remains open.\n";
}

void VirtualPianoPlayer::initializeKeyCache() {
    static thread_local std::unordered_map<std::string, KeySequence> keyCache;
    for (const auto& [note, key] : limited_key_mappings)
        if (!key.empty())
            keyCache.emplace(key, computeKeySequence(key));
    for (const auto& [note, key] : full_key_mappings)
        if (!key.empty())
            keyCache.emplace(key, computeKeySequence(key));
}

void VirtualPianoPlayer::execute_note_event(const NoteEvent& event) noexcept {
    if (!isTrackEnabled(event.trackIndex))
        return;

    // Direct Visual Pianos MidiConnect output. The event has already passed
    // through MIDI parsing, Humanizer 2.0, playability filtering and the
    // repeated-note scheduler, so this only replaces the final QWERTY output.
    if (MidiConnectPlaybackOutputActive()) {
        if (event.isSustain) {
            MidiConnectSendPlaybackSustain(std::clamp(event.sustainValue, 0, 127));
        }
        else {
            const int midiNote = note_name_to_midi(event.note);
            if (midiNote >= 0 && midiNote <= 127) {
                const int velocity = (event.action == EventType::Press)
                    ? getMidiConnectVelocity(event.velocity)
                    : 0;
                MidiConnectSendPlaybackNote(midiNote, velocity);
            }
        }
        return;
    }

    if (!event.isSustain) {
        if (event.action == EventType::Press) {
            if (enable_volume_adjustment.load(std::memory_order_relaxed)) {
                AdjustVolumeBasedOnVelocity(event.velocity);
            }

            if (enable_velocity_keypress.load(std::memory_order_relaxed) && event.velocity != 0) {
                std::string velocityKey = "alt+" + getVelocityKey(event.velocity);
                if (velocityKey != lastPressedKey) {
                    KeyPress(velocityKey, true);
                    KeyPress(velocityKey, false);
                    lastPressedKey = velocityKey;
                }
            }

            press_key(event.note);
        }
        else {
            release_key(event.note);
        }
    }
    else {
        handle_sustain_event(event);
    }
}

void VirtualPianoPlayer::handle_sustain_event(const NoteEvent& event) {
    switch (currentSustainMode) {
    case SustainMode::IG:
         return;

    case SustainMode::SPACE_DOWN:
        if (event.action == EventType::Press && !isSustainPressed) {
            if (event.sustainValue >= g_sustainCutoff) {
                pressKey(sustain_key_code);
                isSustainPressed = true;
            }
        }
        else if (event.action == EventType::Release && isSustainPressed) {
            if (event.sustainValue < g_sustainCutoff) {
                releaseKey(sustain_key_code);
                isSustainPressed = false;
            }
        }
        break;

    case SustainMode::SPACE_UP:
        if (event.action == EventType::Release && !isSustainPressed) {
            if (event.sustainValue < g_sustainCutoff) {
                pressKey(sustain_key_code);
                isSustainPressed = true;
            }
        }
        else if (event.action == EventType::Press && isSustainPressed) {
            if (event.sustainValue >= g_sustainCutoff) {
                releaseKey(sustain_key_code);
                isSustainPressed = false;
            }
        }
        break;
    }
}
void VirtualPianoPlayer::toggle_play_pause() {
    bool wasPaused = paused.load(std::memory_order_acquire);
    paused.store(!wasPaused, std::memory_order_release);
    if (!wasPaused) {
        // Pausing
        signalPlayback();
        std::this_thread::sleep_for(std::chrono::milliseconds(10)); // Allow some time for playback to stop so it doesn't fail to release sustain 
        release_all_keys();
        unsigned long long current_tsc = __rdtsc();
        unsigned long long tick_diff = current_tsc - last_resume_tsc;
        double elapsed_seconds = static_cast<double>(tick_diff) * inv_cpu_freq;
        auto elapsed_ns = static_cast<std::chrono::nanoseconds::rep>(elapsed_seconds * 1e9 * current_speed + 0.5);
        total_adjusted_time += std::chrono::nanoseconds(elapsed_ns);
        std::cout << "[PLAYBACK] Paused\n";
    }
    else {
        // Resuming
        last_resume_tsc = __rdtsc();
        signalPlayback();
        std::cout << "[PLAYBACK] Resumed\n";
    }
    if (!playback_thread) {
        playback_thread = std::make_unique<std::jthread>(&VirtualPianoPlayer::play_notes, this);
    }
}
void VirtualPianoPlayer::skip(std::chrono::seconds duration) {
    release_all_keys();
    auto skip_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(duration);

    if (!playback_started.load(std::memory_order_acquire)) {
        total_adjusted_time += skip_ns;
        if (total_adjusted_time < std::chrono::nanoseconds(0)) {
            total_adjusted_time = std::chrono::nanoseconds(0);
        }
        buffer_index.store(find_next_event_index(total_adjusted_time), std::memory_order_release);
        return;
    }

    bool song_ended = (buffer_index.load(std::memory_order_acquire) >= note_buffer.size())
        && playback_started.load(std::memory_order_acquire);

    if (song_ended) {
        restart_song();
        total_adjusted_time += skip_ns;
        if (total_adjusted_time < std::chrono::nanoseconds(0)) {
            total_adjusted_time = std::chrono::nanoseconds(0);
        }
        buffer_index.store(find_next_event_index(total_adjusted_time), std::memory_order_release);
        last_resume_tsc = __rdtsc();
    }
    else {
        playback_control.requestSkip(duration);
        signalPlayback();
    }
}

void VirtualPianoPlayer::rewind(std::chrono::seconds duration) {
    release_all_keys();
    auto rewind_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(duration);
    bool ended = (buffer_index.load(std::memory_order_acquire) >= note_buffer.size())
        && playback_started.load(std::memory_order_acquire);

    if (ended) {
        should_stop.store(true, std::memory_order_release);
        signalPlayback();
        if (playback_thread && playback_thread->joinable()) {
            playback_thread->join();
        }
        auto total_len = note_buffer.empty() ? std::chrono::nanoseconds(0) : note_buffer.back()->time;
        total_adjusted_time = (rewind_ns > total_len) ? std::chrono::nanoseconds(0) : total_len - rewind_ns;
        buffer_index.store(find_next_event_index(total_adjusted_time), std::memory_order_release);
        paused.store(false, std::memory_order_release);
        should_stop.store(false, std::memory_order_release);
        last_resume_tsc = __rdtsc();
        playback_thread = std::make_unique<std::jthread>(&VirtualPianoPlayer::play_notes, this); // signaling alone isn't enough so we do this
    }
    else {
        playback_control.requestRewind(duration);
        signalPlayback();
    }
}
bool VirtualPianoPlayer::isTrackEnabled(int trackIndex) const {
    if (trackIndex < 0 || trackIndex >= static_cast<int>(trackMuted.size()))
        return true;
    bool anySolo = false;
    for (const auto& solo : trackSoloed) {
        if (solo->load(std::memory_order_relaxed)) {
            anySolo = true;
            break;
        }
    }
    if (anySolo)
        return trackSoloed[trackIndex]->load(std::memory_order_relaxed);
    return !trackMuted[trackIndex]->load(std::memory_order_relaxed);
}

void VirtualPianoPlayer::set_track_mute(size_t trackIndex, bool mute) {
    if (trackIndex < trackMuted.size())
        trackMuted[trackIndex]->store(mute, std::memory_order_relaxed);
}

void VirtualPianoPlayer::set_track_solo(size_t trackIndex, bool solo) {
    if (trackIndex < trackSoloed.size())
        trackSoloed[trackIndex]->store(solo, std::memory_order_relaxed);
}
