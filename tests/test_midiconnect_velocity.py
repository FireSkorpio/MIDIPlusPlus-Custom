"""Compile the production velocity and output-routing methods with recording sinks.
Run: python3 tests/test_midiconnect_velocity.py (C++20 compiler required).
"""
from pathlib import Path
import os
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / 'MIDIPlusPlus-1.0.4.R5_Rel'
source = (SRC / 'PlaybackCore.cpp').read_text()

def method(signature):
    start = source.index(signature)
    pos = source.index('{', start) + 1
    depth = 1
    while depth:
        depth += (source[pos] == '{') - (source[pos] == '}')
        pos += 1
    return source[start:pos]

harness = r'''
#include "config.hpp"
#include <algorithm>
#include <atomic>
#include <cassert>
#include <string_view>
#include <iostream>
midi::Config& midi::Config::getInstance() { static Config cfg; return cfg; }
enum class EventType { Press, Release };
struct NoteEvent {
    EventType action; bool isSustain; int sustainValue; int velocity;
    int trackIndex; std::string_view note;
};
bool direct = true;
int sent = -1, sustain = -1, volumeCalls = 0, keyboardCalls = 0;
bool MidiConnectPlaybackOutputActive() { return direct; }
void MidiConnectSendPlaybackNote(int, int velocity) { sent = velocity; }
void MidiConnectSendPlaybackSustain(int value) { sustain = value; }
class VirtualPianoPlayer {
public:
    size_t currentVelocityCurveIndex = 0;
    bool trackEnabled = true;
    std::atomic<bool> enable_velocity_keypress{false}, enable_volume_adjustment{false};
    std::string lastPressedKey;
    void setVelocityCurveIndex(size_t);
    int getVelocityStep(int) const;
    int getMidiConnectVelocity(int) const;
    std::string getVelocityKey(int);
    void execute_note_event(const NoteEvent&) noexcept;
    bool isTrackEnabled(int) { return trackEnabled; }
    int note_name_to_midi(std::string_view) { return 60; }
    void AdjustVolumeBasedOnVelocity(int) { ++volumeCalls; }
    void KeyPress(std::string_view, bool) { ++keyboardCalls; }
    void press_key(std::string_view) { ++keyboardCalls; }
    void release_key(std::string_view) { ++keyboardCalls; }
    void handle_sustain_event(const NoteEvent&) {}
};
'''
methods = '\n'.join(method(sig) for sig in [
    'void VirtualPianoPlayer::setVelocityCurveIndex(',
    'int VirtualPianoPlayer::getVelocityStep(',
    'int VirtualPianoPlayer::getMidiConnectVelocity(',
    'std::string VirtualPianoPlayer::getVelocityKey(',
    'void VirtualPianoPlayer::execute_note_event(',
])
tests = r'''
int main() {
    VirtualPianoPlayer p;
    auto& curves = midi::Config::getInstance().playback.customVelocityCurves;
    midi::CustomVelocityCurve custom;
    custom.name = "Soft";
    custom.velocityValues.fill(127); // every attack selects the quietest step
    curves.push_back(custom);
    constexpr char keys[] = "1234567890qwertyuiopasdfghjklzxc";
    p.enable_velocity_keypress = true;
    for (size_t curve = 0; curve < 6; ++curve) {
        p.setVelocityCurveIndex(curve);
        int previous = 0;
        for (int velocity = 1; velocity <= 127; ++velocity) {
            auto key = p.getVelocityKey(velocity);
            auto index = std::string_view(keys).find(key);
            int expected = std::min(127, (int(index) + 1) * 4);
            p.execute_note_event({EventType::Press,false,0,velocity,0,"C4"});
            assert(sent == expected && sent >= previous && sent >= 1 && sent <= 127);
            previous = sent;
            p.execute_note_event({EventType::Release,false,0,velocity,0,"C4"});
            assert(sent == 0); // curve must never transform Note Off
        }
    }
    assert(p.getMidiConnectVelocity(100) == 4); // custom curve actually reduces output
    p.enable_velocity_keypress = false;
    for (int velocity = 1; velocity <= 127; ++velocity)
        assert(p.getMidiConnectVelocity(velocity) == velocity);
    p.enable_velocity_keypress = true;
    p.setVelocityCurveIndex(2);
    assert(p.getMidiConnectVelocity(100) == 80); // inverse threshold semantics
    p.setVelocityCurveIndex(999);
    assert(p.currentVelocityCurveIndex == 5);
    curves.clear(); // deleting the selected custom curve cannot read past vector
    assert(p.getMidiConnectVelocity(100) == 100);
    p.setVelocityCurveIndex(999);
    assert(p.currentVelocityCurveIndex == 4);
    p.execute_note_event({EventType::Press,true,93,0,0,"sustain"});
    assert(sustain == 93);
    p.trackEnabled = false;
    sent = -1;
    p.execute_note_event({EventType::Press,false,0,100,0,"C4"});
    assert(sent == -1);
    assert(keyboardCalls == 0 && volumeCalls == 0); // protocol output emits no ALT/arrow keys
    std::cout << "Passed all five built-ins, custom curves, routing, toggle, release and selection regressions\n";
}
'''
with tempfile.TemporaryDirectory() as tmp:
    cpp = Path(tmp) / 'velocity.cpp'
    binary = Path(tmp) / 'velocity'
    cpp.write_text(harness + methods + tests)
    subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++20', '-I', str(SRC),
                    str(cpp), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
