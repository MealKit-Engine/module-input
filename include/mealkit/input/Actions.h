// Vendored copy of module-input v0.3.2; change it in that repo (tools\module.ps1 update), not here.
#pragma once

#include "mealkit/core/Math.h"
#include "mealkit/core/Reflect.h"
#include "mealkit/core/Types.h"
#include "mealkit/platform/Gamepad.h"

#include <string>
#include <string_view>
#include <vector>

namespace mealkit {
class Input;
}

// Input action mapping (docs/CODING_MODEL.md "Input"). Game code doesn't look at keys and reads only action values:
//   ctx.actions.axis2("move"), ctx.actions.pressed("jump")
// Actions and bindings are in assets/input.bindings ("@format bindings 1"; editor: double-click it in the asset browser):
//   action move Axis2              ← "action <name> [kind]", then the action's fields indented
//     label Move
//     keys W S A D Up Down Left Right
//     pad LeftStick
//   action jump
//     label Jump
//     keys Space
//     pad A
// Bindings changed by the player go in a file of the same format in the user settings folder (changed actions only, binding fields only),
// layered over the project file (unrelated to the content hash).
// Action values are used only on the view side; the game quantizes them into an 8-byte GameInput for the simulation.
namespace mealkit::input {

inline constexpr const char* kBindingsFile = "input.bindings"; // relative to assets (and the name of the player's file)

// Button: pressed. Axis: -1..1 (keys come in "negative positive" pairs). Axis2: length at most 1 (keys in fours: "up down left right").
// Delta, Delta2: change amount this frame (mouse pixels/wheel notches as is, keys and sticks rate × seconds) — camera rotation/zoom.
MEALKIT_ENUM(ActionKind, u8, Button, Axis, Axis2, Delta, Delta2);

// Field descriptions are editor text, so written in English with Korean in engine/res/strings/ko.txt
MEALKIT_STRUCT(Action) {
    MEALKIT_FIELD(ActionKind, kind, ActionKind::Button, "Kind (Button, Axis, Axis2, Delta, Delta2)");
    MEALKIT_FIELD(std::string, label, {}, "Name shown to players|required");
    MEALKIT_FIELD(std::string, keys, {}, "Keys (Axis: negative positive, Axis2: up down left right)");
    MEALKIT_FIELD(std::string, mouse, {}, "Mouse (Left, Right, Middle, WheelUp, WheelDown, Wheel, Move, MoveX, MoveY)");
    MEALKIT_FIELD(std::string, pad, {}, "Gamepad (A, B, X, Y, LeftStick, RightStick, DPad, LeftTrigger ..., -name is negative)");
    MEALKIT_FIELD(f32, rate, 1.0f, "Delta: amount per second from keys and sticks");
    MEALKIT_FIELD(f32, deadzone, 0.2f, "Stick and trigger dead zone (0 to 1)");
    // Project-decided (not kept in the player's file): a Button the player may switch from holding to toggling (accessibility)
    MEALKIT_FIELD(bool, hold, false, "Hold action: the player's toggle setting makes a press switch it on and off");
};

// name ↔ code (names used by binding files and the settings screen). 0 for unknown names.
u8 keyFromName(std::string_view name);
const char* keyName(u8 vk); // nullptr for keys without a name

// Where a binding entry lives. Key: Button keys, and the key slots of Axis (2) / Axis2 (4: up down left right).
// Mouse and Pad: Button only (mouse Left/Right/Middle/WheelUp/WheelDown, gamepad buttons and triggers).
enum class Source : u8 { Key, Mouse, Pad };
// What happens to another entry that already uses the new input: Swap gives it the replaced input, Unbind empties it ("-"), Keep leaves both.
enum class Conflict : u8 { Swap, Unbind, Keep };
const char* padButtonName(u16 button); // a single pad::* button's binding name (nullptr if not a single button)

// Last used device (for matching button prompts to the device)
enum class Device : u8 { KeyboardMouse, Gamepad };

// The engine makes one per process (window) and passes it as GameContext::actions. The game only reads it.
class Actions {
public:
    Actions();
    ~Actions();
    Actions(const Actions&) = delete;
    Actions& operator=(const Actions&) = delete;

    // Binding file changed by the player (usually game::userFolder(settings) + "/input.bindings"). Empty string = none.
    void setUserFile(std::string path);
    // Reads assets/input.bindings and the user file. update checks file times every 0.25 s and rereads.
    void load();

    // Once per frame (engine, before game update). Devices not allowed are treated as pressing nothing.
    // menuKeys: a menu has the keyboard, so with keyboardAllowed off the ui.* actions alone still read keys (the game gets none).
    // A ui.* key already held when they start reading (the Enter that ended typing) counts only after it is let go.
    // confirmTaken: a screen uses the keys and gamepad buttons of ui.confirm (ui::System::takesConfirm), so no other action reads them until they
    // are let go.
    void update(const Input& input, const PadState& pad, bool keyboardAllowed, bool mouseAllowed, f64 dt, bool menuKeys = false, bool confirmTaken = false);
    // All values released (when the window loses focus, when a match restarts)
    void clear();
    // A finger that drags on the screen, in pixels (y down): the next update adds it to the Delta2 actions bound to the gamepad's RightStick, as it
    // is (no rate, no dead zone). On-screen controls turn the camera with it
    void addLook(Vec2 pixels);
    // Player setting sensitivity/Y-axis invert: multiplied into the mouse and gamepad parts of Delta2 actions (camera rotation) (before input quantization, view side only)
    void setLookSettings(f32 mouseScale, f32 padScale, bool invertMouseY, bool invertPadY);

    // Read by name. Missing actions are 0 and warn once per name.
    bool down(std::string_view action) const;
    bool pressed(std::string_view action) const;  // pressed this frame
    bool released(std::string_view action) const; // released this frame
    f32 axis(std::string_view action) const;      // Axis, Delta (Button is 0/1)
    Vec2 axis2(std::string_view action) const;    // Axis2, Delta2
    Device lastDevice() const;
    // Accessibility: Button actions marked `hold` switch on at one press and off at the next (instead of being down only while held)
    void setToggleHolds(bool on);

    // Bindings (settings screen): current values (project + user), change, revert, save to the user file (only rows differing from the project)
    u32 count() const;
    const std::string& id(u32 index) const;
    const Action& binding(u32 index) const;
    bool setBinding(std::string_view action, const Action& binding);
    void resetBinding(std::string_view action);
    // Slot-wise editing (settings screen). A slot is one entry: Button, any Source: the n-th key/mouse/pad word; Axis: 0 negative, 1 positive;
    // Axis2: 0 up, 1 down, 2 left, 3 right (first group). Other entries of the action stay as they are.
    u32 slotCount(u32 index, Source source) const;                      // 0 when the kind has no such slots
    std::string entry(u32 index, Source source, u32 slot) const;         // "" when empty
    // Replaces one entry with `name` (key/mouse/pad name; "-" or "" empties it) and settles a clash with another entry per `conflict`.
    // False for an unknown name or a slot the kind doesn't have. Doesn't save (saveUser).
    bool assign(std::string_view action, Source source, u32 slot, std::string_view name, Conflict conflict = Conflict::Swap);
    bool hasDuplicate(u32 index, Source source, u32 slot) const;        // another entry uses the same input (ui.* actions excluded)
    bool saveUser() const;

private:
    struct Impl;
    Impl* m;
};

// The bindings format is text::readBlocks/writeBlocks with keyword "action" (args = kind) and text::kBindings.
// Checks a bindings file's text (editor text view): format, unknown fields, bad values, unknown key and button names
bool checkBindings(std::string_view source, const std::string& path, std::vector<std::string>& errors);

} // namespace mealkit::input
