// Unit tests of the input module, built into the engine's mealkit_tests (engine repo builds only; docs/ENGINE_MODULES.md "Tests").
//   mealkit_tests --only input
#include <limits>
#include <atomic>

#include "mealkit/core/SystemRegistry.h"
#include "mealkit/core/Composition.h"
#include "mealkit/core/DetMath.h"
#include "mealkit/core/Hash.h"
#include "mealkit/core/Log.h"
#include "mealkit/core/Memory.h"
#include "mealkit/core/Random.h"
#if MEALKIT_TEST_FRONT // front end (bug reports, audio): not in the Linux/macOS headless build
#include "mealkit/platform/ProcessPool.h"
#include <chrono>
#include <thread>
#endif
#include "mealkit/core/Zip.h"
#include "mealkit/input/Actions.h"
#include "mealkit/jobs/Jobs.h"
#include "mealkit/core/Clock.h"
#include "mealkit/platform/Socket.h"
#include "mealkit/core/Reflect.h"
#include "mealkit/core/TextFormat.h"
#include "mealkit/platform/Input.h"
#include "mealkit/platform/Pack.h"
#include "mealkit/platform/Paths.h"

#include "TestRegistry.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

using namespace mealkit;

namespace {

// A menu with the focus: ui.* reads the keys the game doesn't get
TEST_CASE(input, input_menu_keys) {
    const std::string oldRoot = projectRoot();
    const std::string dir = executableDirectory() + "/test_input_menu";
    createDirectories(dir + "/assets");
    TEST_CHECK(writeTextFile(dir + "/assets/input.bindings", "@format bindings 1\naction jump\n  keys Enter\naction ui.confirm\n  keys Enter\n"));
    setProjectRoot(dir);
    input::Actions actions;
    actions.load();
    Input in;
    const PadState pad;
    in.setKey(key::Enter, true);
    actions.update(in, pad, false, true, 0.1, true);
    TEST_CHECK(actions.pressed("ui.confirm") && !actions.down("jump"));
    in.setKey(key::Enter, false);
    actions.update(in, pad, false, true, 0.1, true);
    in.setKey(key::Enter, true); // typed into a text field, and still held when the menu has the keys again
    actions.update(in, pad, false, true, 0.1);
    TEST_CHECK(!actions.down("ui.confirm"));
    actions.update(in, pad, false, true, 0.1, true);
    TEST_CHECK(!actions.down("ui.confirm"));
    in.setKey(key::Enter, false);
    actions.update(in, pad, false, true, 0.1, true);
    in.setKey(key::Enter, true);
    actions.update(in, pad, false, true, 0.1, true);
    TEST_CHECK(actions.pressed("ui.confirm"));
    setProjectRoot(oldRoot);
}

// Enter on a screen that shows no focus (a dialogue line): the other actions on the key wait until it is let go
TEST_CASE(input, input_confirm_taken) {
    const std::string oldRoot = projectRoot();
    const std::string dir = executableDirectory() + "/test_input_confirm";
    createDirectories(dir + "/assets");
    TEST_CHECK(writeTextFile(dir + "/assets/input.bindings", "@format bindings 1\naction chat\n  keys Enter\naction jump\n  keys Space\naction ui.confirm\n  keys Enter\n"));
    setProjectRoot(dir);
    input::Actions actions;
    actions.load();
    Input in;
    const PadState pad;
    in.setKey(key::Enter, true);
    in.setKey(key::Space, true);
    actions.update(in, pad, true, true, 0.1, true, true);
    TEST_CHECK(actions.pressed("ui.confirm") && !actions.down("chat") && actions.down("jump"));
    actions.update(in, pad, true, true, 0.1, true, false); // the press closed the screen
    TEST_CHECK(!actions.down("chat"));
    in.setKey(key::Enter, false);
    actions.update(in, pad, true, true, 0.1, true, false);
    in.setKey(key::Enter, true);
    actions.update(in, pad, true, true, 0.1, true, false);
    TEST_CHECK(actions.pressed("chat"));
    setProjectRoot(oldRoot);
}

// The same for the gamepad: A advances a dialogue line and jumps, and must do only the first while the screen takes it
TEST_CASE(input, input_confirm_taken_pad) {
    const std::string oldRoot = projectRoot();
    const std::string dir = executableDirectory() + "/test_input_confirm_pad";
    createDirectories(dir + "/assets");
    TEST_CHECK(writeTextFile(dir + "/assets/input.bindings", "@format bindings 1\naction jump\n  pad A\naction push\n  pad X\naction ui.confirm\n  pad A\n"));
    setProjectRoot(dir);
    input::Actions actions;
    actions.load();
    const Input in;
    PadState pad;
    pad.connected = true;
    pad.buttons = pad::A | pad::X;
    actions.update(in, pad, true, true, 0.1, false, true);
    TEST_CHECK(actions.pressed("ui.confirm") && !actions.down("jump") && !actions.pressed("jump") && actions.down("push"));
    actions.update(in, pad, true, true, 0.1, false, false); // the press closed the screen, the button is still held
    TEST_CHECK(!actions.down("jump") && !actions.pressed("jump"));
    pad.buttons = 0;
    actions.update(in, pad, true, true, 0.1, false, false);
    pad.buttons = pad::A;
    actions.update(in, pad, true, true, 0.1, false, false);
    TEST_CHECK(actions.pressed("jump"));
    // A button already held when a screen opens goes the same way: taken while the screen is there
    actions.update(in, pad, true, true, 0.1, false, true);
    TEST_CHECK(!actions.down("jump"));
    setProjectRoot(oldRoot);
}

TEST_CASE(input, input_actions) {
    // assets/input.bindings in a temp project folder
    const std::string oldRoot = projectRoot();
    const std::string dir = executableDirectory() + "/test_input_actions";
    createDirectories(dir + "/assets");
    TEST_CHECK(writeTextFile(dir + "/assets/input.bindings",
                             "@format bindings 1\n"
                             "action move Axis2\n  keys W S A D\n  pad LeftStick\n"
                             "# a comment\n"
                             "action jump\n  keys Space\n  pad A\n"
                             "action zoom Delta\n  keys Q E\n  mouse Wheel\n  pad DPadUp -DPadDown\n  rate 10\n"));
    removeFile(dir + "/user.bindings");
    setProjectRoot(dir);
    input::Actions actions;
    actions.setUserFile(dir + "/user.bindings");
    actions.load();
    TEST_CHECK(actions.count() == 3);

    Input in;
    PadState pad;
    in.setKey('W', true);
    in.setKey('D', true);
    actions.update(in, pad, true, true, 0.1);
    const Vec2 m = actions.axis2("move");
    TEST_CHECK(std::fabs(length(m) - 1.0f) < 1e-5f && m.x > 0.7f && m.y > 0.7f); // diagonals have length 1 too
    actions.update(in, pad, false, true, 0.1); // released while not receiving the keyboard
    TEST_CHECK(length(actions.axis2("move")) == 0.0f);

    in.beginFrame();
    in.setKey(key::Space, true);
    actions.update(in, pad, true, true, 0.1);
    TEST_CHECK(actions.pressed("jump") && actions.down("jump"));
    in.beginFrame();
    actions.update(in, pad, true, true, 0.1);
    TEST_CHECK(!actions.pressed("jump") && actions.down("jump"));
    in.beginFrame();
    in.setKey(key::Space, false);
    actions.update(in, pad, true, true, 0.1);
    TEST_CHECK(actions.released("jump") && !actions.down("jump"));

    in.beginFrame();
    in.setKey('E', true);
    in.addWheel(1.0f);
    actions.update(in, pad, true, true, 0.5);
    TEST_CHECK(std::fabs(actions.axis("zoom") - 6.0f) < 1e-5f); // keys are rate × seconds, the wheel notches as is

    // Gamepad: 0 inside the deadzone, rescaled to 0..1 outside
    in.beginFrame();
    in.clear();
    pad.connected = true;
    pad.leftX = 0.1f;
    actions.update(in, pad, true, true, 0.1);
    TEST_CHECK(length(actions.axis2("move")) == 0.0f);
    pad.leftX = 0.6f;
    pad.buttons = pad::A;
    actions.update(in, pad, true, true, 0.1);
    TEST_CHECK(std::fabs(actions.axis2("move").x - 0.5f) < 1e-5f && actions.pressed("jump"));
    TEST_CHECK(actions.lastDevice() == input::Device::Gamepad);
    pad.buttons = pad::DPadDown; // "-name" is the negative side
    actions.update(in, pad, true, true, 0.5);
    TEST_CHECK(std::fabs(actions.axis("zoom") + 5.0f) < 1e-5f);
    pad = {};

    // Keys rebound by the player: only changed rows are saved to the user file, and rereading overlays them on the project values
    input::Action jump = actions.binding(1);
    jump.keys = "J";
    TEST_CHECK(actions.setBinding("jump", jump) && actions.saveUser());
    input::Actions again;
    again.setUserFile(dir + "/user.bindings");
    again.load();
    TEST_CHECK(again.binding(1).keys == "J" && again.binding(1).pad == "A" && again.binding(0).keys == "W S A D");
    in.beginFrame();
    in.setKey('J', true);
    again.update(in, pad, true, true, 0.1);
    TEST_CHECK(again.down("jump"));
    again.resetBinding("jump");
    TEST_CHECK(again.saveUser() && !fileExists(dir + "/user.bindings")); // all defaults deletes the file
    // A player file from before 0.9.28 ("@format table 1", "row <action>") still overrides
    TEST_CHECK(writeTextFile(dir + "/user.bindings", "# old\n@format table 1\n\nrow jump\nkeys K\n"));
    input::Actions old;
    old.setUserFile(dir + "/user.bindings");
    old.load();
    TEST_CHECK(old.binding(1).keys == "K" && old.binding(1).pad == "A");
    removeFile(dir + "/user.bindings");
    std::vector<std::string> bindErrors;
    TEST_CHECK(input::checkBindings("@format bindings 1\naction a\n  keys Nope\n  frob 1\n", "x.bindings", bindErrors) == false);
    std::string bindText;
    for (const std::string& e : bindErrors) bindText += e + "\n";
    TEST_CHECK(bindText.find("Nope") != std::string::npos && bindText.find("frob") != std::string::npos);

    TEST_CHECK(input::keyFromName("Space") == key::Space && input::keyFromName("q") == 'Q' && input::keyFromName("Nope") == 0);
    TEST_CHECK(std::string(input::keyName('Q')) == "Q" && std::string(input::keyName(key::Enter)) == "Enter");
    setProjectRoot(oldRoot);
}

TEST_CASE(input, input_slots_and_toggle) {
    const std::string oldRoot = projectRoot();
    const std::string dir = executableDirectory() + "/test_input_slots";
    createDirectories(dir + "/assets");
    TEST_CHECK(writeTextFile(dir + "/assets/input.bindings",
                             "@format bindings 1\n"
                             "action move Axis2\n  keys W S A D\n  pad LeftStick\n"
                             "action jump\n  keys Space Up\n  pad A\n"
                             "action fire\n  keys F\n  mouse Left\n  hold true\n"
                             "action ui.confirm\n  keys Enter\n"));
    removeFile(dir + "/user.bindings");
    setProjectRoot(dir);
    input::Actions a;
    a.setUserFile(dir + "/user.bindings");
    a.load();
    using input::Source;
    TEST_CHECK(a.slotCount(0, Source::Key) == 4 && a.slotCount(0, Source::Mouse) == 0 && a.slotCount(1, Source::Key) == 3);

    // One entry of a Button changes, the alternate key and the other devices stay
    TEST_CHECK(a.assign("jump", Source::Key, 0, "J") && a.binding(1).keys == "J Up" && a.binding(1).pad == "A");
    // A move direction takes a key
    TEST_CHECK(a.assign("move", Source::Key, 0, "I") && a.binding(0).keys == "I S A D");
    // Taking a key another action uses swaps: fire's F goes to jump's old J, jump gets F
    TEST_CHECK(a.assign("jump", Source::Key, 0, "F") && a.binding(1).keys == "F Up" && a.binding(2).keys == "J");
    // A move key can't also be a button: S taken by fire, move's down gets fire's old J
    TEST_CHECK(a.assign("fire", Source::Key, 0, "S") && a.binding(2).keys == "S" && a.binding(0).keys == "I J A D");
    // ui.* actions never clash, Unbind empties the other, Keep leaves both
    TEST_CHECK(a.assign("jump", Source::Key, 1, "Enter") && !a.hasDuplicate(1, Source::Key, 1));
    TEST_CHECK(a.assign("jump", Source::Key, 1, "A", input::Conflict::Unbind) && a.binding(0).keys == "I J - D");
    TEST_CHECK(a.assign("jump", Source::Key, 1, "I", input::Conflict::Keep) && a.hasDuplicate(1, Source::Key, 1) && a.hasDuplicate(0, Source::Key, 0));
    // Mouse and pad entries, bad names and kinds without slots
    TEST_CHECK(a.assign("fire", Source::Mouse, 0, "Right") && a.binding(2).mouse == "Right");
    TEST_CHECK(a.assign("jump", Source::Pad, 0, "X") && a.binding(1).pad == "X");
    TEST_CHECK(a.assign("fire", Source::Pad, 0, "X") && a.binding(2).pad == "X" && a.binding(1).pad.empty()); // jump gave up X (its old pad entry went nowhere)
    TEST_CHECK(!a.assign("jump", Source::Key, 0, "Nope") && !a.assign("move", Source::Mouse, 0, "Left") && !a.assign("move", Source::Key, 4, "Q"));
    TEST_CHECK(std::string(input::padButtonName(pad::A)) == "A" && input::padButtonName(0) == nullptr);
    TEST_CHECK(a.saveUser());
    input::Actions again;
    again.setUserFile(dir + "/user.bindings");
    again.load();
    TEST_CHECK(again.binding(2).mouse == "Right" && again.binding(0).keys == a.binding(0).keys);

    // Toggle holds: a `hold` Button switches on at one press and off at the next; others stay held-only
    Input in;
    PadState pad;
    a.setToggleHolds(true);
    in.setKey('S', true); // fire's key now
    a.update(in, pad, true, true, 0.1);
    TEST_CHECK(a.pressed("fire") && a.down("fire"));
    in.beginFrame();
    in.setKey('S', false);
    a.update(in, pad, true, true, 0.1);
    TEST_CHECK(a.down("fire") && !a.released("fire")); // let go: still on
    in.beginFrame();
    in.setKey('S', true);
    a.update(in, pad, true, true, 0.1);
    TEST_CHECK(!a.down("fire") && a.released("fire")); // pressed again: off
    in.beginFrame();
    in.setKey('S', false);
    in.setKey('F', true); // jump is not `hold`
    a.update(in, pad, true, true, 0.1);
    TEST_CHECK(a.down("jump"));
    in.beginFrame();
    in.setKey('F', false);
    a.update(in, pad, true, true, 0.1);
    TEST_CHECK(!a.down("jump"));
    a.setToggleHolds(false);
    in.beginFrame();
    in.setKey('S', true);
    a.update(in, pad, true, true, 0.1);
    in.beginFrame();
    in.setKey('S', false);
    a.update(in, pad, true, true, 0.1);
    TEST_CHECK(!a.down("fire")); // held-only again
    removeFile(dir + "/user.bindings");
    setProjectRoot(oldRoot);
}

} // namespace
