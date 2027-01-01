// Vendored copy of module-input v0.3.2; change it in that repo (tools\module.ps1 update), not here.
#include "mealkit/input/Actions.h"

#include "mealkit/core/Log.h"
#include "mealkit/core/TextFormat.h"
#include "mealkit/platform/Input.h"
#include "mealkit/platform/Paths.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace mealkit::input {
namespace {

constexpr f64 kFileCheckSeconds = 0.25;
constexpr f32 kTriggerPressed = 0.5f; // value at which a trigger counts as pressed when used as a button

struct KeyName {
    const char* name;
    u8 vk;
};
// Letters (A-Z) and digits (0-9) are the character itself (same as Win32 virtual key codes)
constexpr KeyName kKeyNames[] = {
    {"Backspace", key::Backspace}, {"Tab", key::Tab},     {"Enter", key::Enter}, {"Shift", key::Shift},
    {"Control", key::Control},     {"Alt", key::Alt},     {"Escape", key::Escape}, {"Space", key::Space},
    {"Left", key::Left},           {"Up", key::Up},       {"Right", key::Right}, {"Down", key::Down},
    {"F1", 0x70},  {"F2", 0x71},  {"F3", 0x72},  {"F4", 0x73},  {"F5", 0x74},  {"F6", 0x75},
    {"F7", 0x76},  {"F8", 0x77},  {"F9", 0x78},  {"F10", 0x79}, {"F11", 0x7A}, {"F12", 0x7B},
};

enum class MouseSource : u8 { Left, Right, Middle, WheelUp, WheelDown, Wheel, Move, MoveX, MoveY };
constexpr const char* kMouseNames[] = {"Left", "Right", "Middle", "WheelUp", "WheelDown", "Wheel", "Move", "MoveX", "MoveY"};

enum class PadAnalog : u8 { None, LeftX, LeftY, RightX, RightY, LeftTrigger, RightTrigger, LeftStick, RightStick, DPad };
struct PadName {
    const char* name;
    u16 button;
    PadAnalog analog;
};
constexpr PadName kPadNames[] = {
    {"A", pad::A, PadAnalog::None},
    {"B", pad::B, PadAnalog::None},
    {"X", pad::X, PadAnalog::None},
    {"Y", pad::Y, PadAnalog::None},
    {"LeftShoulder", pad::LeftShoulder, PadAnalog::None},
    {"RightShoulder", pad::RightShoulder, PadAnalog::None},
    {"Back", pad::Back, PadAnalog::None},
    {"Start", pad::Start, PadAnalog::None},
    {"LeftThumb", pad::LeftThumb, PadAnalog::None},
    {"RightThumb", pad::RightThumb, PadAnalog::None},
    {"DPadUp", pad::DPadUp, PadAnalog::None},
    {"DPadDown", pad::DPadDown, PadAnalog::None},
    {"DPadLeft", pad::DPadLeft, PadAnalog::None},
    {"DPadRight", pad::DPadRight, PadAnalog::None},
    {"LeftX", 0, PadAnalog::LeftX},
    {"LeftY", 0, PadAnalog::LeftY},
    {"RightX", 0, PadAnalog::RightX},
    {"RightY", 0, PadAnalog::RightY},
    {"LeftTrigger", 0, PadAnalog::LeftTrigger},
    {"RightTrigger", 0, PadAnalog::RightTrigger},
    {"LeftStick", 0, PadAnalog::LeftStick},
    {"RightStick", 0, PadAnalog::RightStick},
    {"DPad", 0, PadAnalog::DPad},
};

std::vector<std::string> words(const std::string& s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
        size_t j = i;
        while (j < s.size() && s[j] != ' ' && s[j] != '\t') ++j;
        if (j > i) out.push_back(s.substr(i, j - i));
        i = j;
    }
    return out;
}

bool is2D(ActionKind k) { return k == ActionKind::Axis2 || k == ActionKind::Delta2; }
bool isDelta(ActionKind k) { return k == ActionKind::Delta || k == ActionKind::Delta2; }

// Rescales only the part outside the deadzone to 0..1
f32 dead1(f32 v, f32 dz) {
    const f32 a = std::fabs(v);
    if (a <= dz || dz >= 1.0f) return 0.0f;
    return std::copysign(std::min((a - dz) / (1.0f - dz), 1.0f), v);
}
Vec2 dead2(Vec2 v, f32 dz) {
    const f32 len = length(v);
    if (len <= dz || dz >= 1.0f) return {};
    return v * (std::min((len - dz) / (1.0f - dz), 1.0f) / len);
}

// One row pre-read: names aren't looked up every frame
struct Bound {
    std::string id;
    Action def;
    std::vector<u8> keys; // 0 = empty slot ("-")
    std::vector<MouseSource> mouse;
    std::vector<const PadName*> pad;
    std::vector<f32> padSign; // "-DPadDown" = -1
    bool down = false, prevDown = false;
    bool rawDown = false, latched = false; // toggle holds: the physical state and the toggled one
    bool heldOver = false; // ui.*: its key was down while it didn't read the keyboard, and still is
    f32 value = 0.0f;
    Vec2 value2{};
};

void parse(Bound& b, std::string* warnings) {
    b.keys.clear();
    b.mouse.clear();
    b.pad.clear();
    b.padSign.clear();
    auto warn = [&](const char* what, const std::string& name) {
        if (warnings) *warnings += "action " + b.id + ": unknown " + what + " '" + name + "'\n";
    };
    for (const std::string& w : words(b.def.keys)) {
        const u8 vk = w == "-" ? 0 : keyFromName(w);
        if (!vk && w != "-") warn("key", w);
        b.keys.push_back(vk);
    }
    const size_t group = b.def.kind == ActionKind::Axis || b.def.kind == ActionKind::Delta ? 2 : is2D(b.def.kind) ? 4 : 1;
    if (b.keys.size() % group != 0 && warnings)
        *warnings += "action " + b.id + ": keys come in groups of " + std::to_string(group) + "\n";
    for (const std::string& w : words(b.def.mouse)) {
        bool found = false;
        for (u32 i = 0; i < std::size(kMouseNames); ++i)
            if (w == kMouseNames[i]) {
                b.mouse.push_back(static_cast<MouseSource>(i));
                found = true;
            }
        if (!found) warn("mouse input", w);
    }
    for (const std::string& w : words(b.def.pad)) {
        const bool negative = w.size() > 1 && w[0] == '-';
        const std::string name = negative ? w.substr(1) : w;
        const PadName* p = nullptr;
        for (const PadName& n : kPadNames)
            if (name == n.name) p = &n;
        if (!p) {
            warn("gamepad input", w);
            continue;
        }
        b.pad.push_back(p);
        b.padSign.push_back(negative ? -1.0f : 1.0f);
    }
}

bool sameBinding(const Action& a, const Action& b) {
    return a.keys == b.keys && a.mouse == b.mouse && a.pad == b.pad && a.rate == b.rate && a.deadzone == b.deadzone;
}

// A block's fields, with the header's kind ("action move Axis2") as the kind field
reflect::TextFields fieldsOf(const text::Block& b) {
    reflect::TextFields f;
    if (!b.args.empty()) f.emplace_back("kind", b.args);
    f.insert(f.end(), b.fields.begin(), b.fields.end());
    return f;
}

// Player files written before engine 0.9.28 are "@format table 1" ("row <action>" + field lines): read them as the bindings format
// (rewritten in the new format on the next saveUser). Project files are converted by tools\upgrade_project.ps1.
std::string migrateOldTable(const std::string& source) {
    size_t pos = 0;
    bool old = false;
    while (pos < source.size()) {
        const size_t end = source.find('\n', pos);
        const std::string_view line = text::trim(std::string_view(source).substr(pos, end == std::string::npos ? std::string::npos : end - pos));
        pos = end == std::string::npos ? source.size() : end + 1;
        if (line.empty() || line.front() == '#') continue;
        old = line.rfind("@format table", 0) == 0 || line.rfind("row ", 0) == 0;
        break;
    }
    if (!old) return source;
    std::string out = text::formatLine(text::kBindings) + "\n";
    pos = 0;
    while (pos < source.size()) {
        const size_t end = source.find('\n', pos);
        const std::string_view line = text::trim(std::string_view(source).substr(pos, end == std::string::npos ? std::string::npos : end - pos));
        pos = end == std::string::npos ? source.size() : end + 1;
        if (line.empty() || line.front() == '#' || line.front() == '@') continue;
        if (line.rfind("row ", 0) == 0) out += "action " + std::string(text::trim(line.substr(4))) + "\n";
        else out += "  " + std::string(line) + "\n";
    }
    return out;
}

// Fields kept in the user file (kind/name come from the project)
bool userField(const std::string& path) {
    return path == "keys" || path == "mouse" || path == "pad" || path == "rate" || path == "deadzone";
}

// ---- Slot-wise editing ----
std::string& fieldOf(Action& a, Source s) { return s == Source::Key ? a.keys : s == Source::Mouse ? a.mouse : a.pad; }
const std::string& fieldOf(const Action& a, Source s) { return s == Source::Key ? a.keys : s == Source::Mouse ? a.mouse : a.pad; }

// Number of editable slots of an action for a source (Button: words present + one free; Axis 2; Axis2 4)
u32 slotsOf(const Action& a, Source s) {
    switch (a.kind) {
    case ActionKind::Button: return static_cast<u32>(words(fieldOf(a, s)).size()) + 1;
    case ActionKind::Axis: return s == Source::Key ? 2u : 0u;
    case ActionKind::Axis2: return s == Source::Key ? 4u : 0u;
    default: return 0;
    }
}

std::string join(const std::vector<std::string>& w) {
    std::string out;
    for (const std::string& x : w) out += (out.empty() ? "" : " ") + x;
    return out;
}

std::string entryOf(const Action& a, Source s, u32 slot) {
    const std::vector<std::string> w = words(fieldOf(a, s));
    if (slot >= w.size() || w[slot] == "-") return {};
    return w[slot];
}

// Normalizes a name ("a" → "A"; key names are case-sensitive except single letters); empty string if unknown for the source
std::string canonical(Source s, std::string_view name) {
    if (s == Source::Key) {
        const char* n = keyName(keyFromName(name));
        return keyFromName(name) && n ? n : std::string();
    }
    if (s == Source::Mouse) {
        for (const char* n : kMouseNames) if (name == n) return n;
        return {};
    }
    for (const PadName& p : kPadNames) if (name == p.name) return p.name;
    return {};
}

void setEntry(Action& a, Source s, u32 slot, const std::string& name) {
    std::vector<std::string> w = words(fieldOf(a, s));
    const size_t need = a.kind == ActionKind::Button ? slot + 1 : (s == Source::Key ? (a.kind == ActionKind::Axis2 ? 4u : 2u) : 0u);
    while (w.size() < std::max<size_t>(need, slot + 1)) w.push_back("-");
    w[slot] = name.empty() ? "-" : name;
    if (a.kind == ActionKind::Button) // trailing empty slots of a Button mean nothing
        while (!w.empty() && w.back() == "-") w.pop_back();
    fieldOf(a, s) = join(w);
}

// A slot's inputs clash when the same input name sits in a Button's slot, or in a key slot of any kind (a key can't be both a move key and a button)
bool clashEligible(const Action& a, Source s) { return a.kind == ActionKind::Button || (s == Source::Key && (a.kind == ActionKind::Axis || a.kind == ActionKind::Axis2)); }
bool uiAction(const std::string& id) { return id.rfind("ui.", 0) == 0; }

} // namespace

const char* padButtonName(u16 button) {
    for (const PadName& p : kPadNames)
        if (p.button && p.button == button && p.analog == PadAnalog::None) return p.name;
    return nullptr;
}

u8 keyFromName(std::string_view name) {
    if (name.size() == 1) {
        const char c = name[0];
        if (c >= 'A' && c <= 'Z') return static_cast<u8>(c);
        if (c >= 'a' && c <= 'z') return static_cast<u8>(c - 'a' + 'A');
        if (c >= '0' && c <= '9') return static_cast<u8>(c);
    }
    for (const KeyName& k : kKeyNames)
        if (name == k.name) return k.vk;
    return 0;
}

const char* keyName(u8 vk) {
    static char letters[36][2];
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        const u32 i = vk >= 'A' ? 10u + (vk - 'A') : static_cast<u32>(vk - '0');
        letters[i][0] = static_cast<char>(vk);
        letters[i][1] = 0;
        return letters[i];
    }
    for (const KeyName& k : kKeyNames)
        if (vk == k.vk) return k.name;
    return nullptr;
}

struct Actions::Impl {
    std::vector<Bound> actions;
    std::vector<Action> project; // project file values (for reverting and diffing against the user file)
    std::string userFile;
    std::string projectPath;
    unsigned long long projectTime = 0, userTime = 0;
    f64 time = 0.0, nextCheck = 0.0;
    Device device = Device::KeyboardMouse;
    f32 mouseScale = 1.0f, padScale = 1.0f;
    Vec2 look{}; // addLook, until the next update
    bool invertMouseY = false, invertPadY = false;
    bool toggleHolds = false;
    std::array<bool, 256> taken{}; // keys held since a screen used them as ui.confirm
    u16 takenButtons = 0;          // the same for gamepad buttons
    mutable std::vector<std::string> warned;

    const Bound* find(std::string_view name) const {
        for (const Bound& b : actions)
            if (b.id == name) return &b;
        for (const std::string& w : warned)
            if (w == name) return nullptr;
        warned.emplace_back(name);
        MEALKIT_WARN("Input: no action '%.*s' in assets/%s", static_cast<int>(name.size()), name.data(), kBindingsFile);
        return nullptr;
    }
    Bound* find(std::string_view name) { return const_cast<Bound*>(static_cast<const Impl*>(this)->find(name)); }

    void load() {
        projectPath = findAsset(std::string("assets/") + kBindingsFile);
        projectTime = projectPath.empty() ? 0 : fileWriteTime(projectPath);
        userTime = userFile.empty() ? 0 : fileWriteTime(userFile);
        std::vector<text::Block> entries;
        std::string warnings;
        if (!projectPath.empty()) readFile(projectPath, entries, warnings);
        else MEALKIT_WARN("Input: assets/%s not found - the game has no actions", kBindingsFile);
        std::vector<Bound> next(entries.size());
        project.assign(entries.size(), Action{});
        for (size_t i = 0; i < entries.size(); ++i) {
            next[i].id = entries[i].name;
            reflect::fromText(reflect::typeOf<Action>(), &project[i], fieldsOf(entries[i]), &warnings);
            next[i].def = project[i];
        }
        // User file: only overrides binding fields of actions with the same name (vanished actions are ignored)
        if (userTime != 0) {
            std::vector<text::Block> user;
            readFile(userFile, user, warnings);
            for (const text::Block& u : user)
                for (Bound& b : next)
                    if (b.id == u.name) {
                        reflect::TextFields fields;
                        for (const auto& f : u.fields)
                            if (userField(f.first)) fields.push_back(f);
                        reflect::fromText(reflect::typeOf<Action>(), &b.def, fields);
                    }
        }
        for (Bound& b : next) {
            parse(b, &warnings);
            for (const Bound& old : actions) // held state carries over even after a reload
                if (old.id == b.id) b.down = b.prevDown = old.down, b.heldOver = old.heldOver;
        }
        if (!warnings.empty()) MEALKIT_WARN("Input: %s", warnings.c_str());
        actions = std::move(next);
        warned.clear();
    }

    static void readFile(const std::string& path, std::vector<text::Block>& out, std::string& warnings) {
        std::string source;
        if (!readTextFile(path, source)) {
            warnings += path + ": can't read\n";
            return;
        }
        source = migrateOldTable(source);
        std::vector<std::string> errors;
        text::readBlocks(source, text::kBindings, path, "action", out, errors);
        for (const std::string& e : errors) warnings += e + "\n";
    }

    void poll() {
        if (time < nextCheck) return;
        nextCheck = time + kFileCheckSeconds;
        const std::string path = findAsset(std::string("assets/") + kBindingsFile);
        const unsigned long long t = path.empty() ? 0 : fileWriteTime(path);
        const unsigned long long u = userFile.empty() ? 0 : fileWriteTime(userFile);
        if (path != projectPath || t != projectTime || u != userTime) {
            load();
            MEALKIT_INFO("Input: %u action(s) from %s", static_cast<u32>(actions.size()),
                         path.empty() ? "(no input.bindings)" : path.c_str());
        }
    }
};

Actions::Actions() : m(new Impl()) {}
Actions::~Actions() { delete m; }

void Actions::setUserFile(std::string path) { m->userFile = std::move(path); }
void Actions::load() { m->load(); }

void Actions::update(const Input& input, const PadState& padState, bool keyboardAllowed, bool mouseAllowed, f64 dt, bool menuKeys, bool confirmTaken) {
    m->time += dt;
    m->poll();
    const f32 seconds = static_cast<f32>(dt);
    bool usedKeyboard = false, usedPad = false;
    // The keys of ui.confirm while a screen uses them: until let go, also when the press closed the screen
    std::array<bool, 256> taken{};
    for (const Bound& b : m->actions)
        if (b.id == "ui.confirm")
            for (u8 k : b.keys) taken[k] = k && input.keyDown(k) && (confirmTaken || m->taken[k]);
    m->taken = taken;
    u16 takenButtons = 0;
    for (const Bound& b : m->actions)
        if (b.id == "ui.confirm" && padState.connected)
            for (const PadName* p : b.pad)
                if (p->button && (padState.buttons & p->button) && (confirmTaken || (m->takenButtons & p->button)))
                    takenButtons = static_cast<u16>(takenButtons | p->button);
    m->takenButtons = takenButtons;
    for (Bound& b : m->actions) {
        const ActionKind kind = b.def.kind;
        const f32 dz = std::clamp(b.def.deadzone, 0.0f, 0.99f);
        const f32 rate = isDelta(kind) ? b.def.rate * seconds : 1.0f; // keys/sticks → change amount this frame
        bool down = false;
        f32 v = 0.0f, mouseV = 0.0f;
        Vec2 v2{}, mouse2{};
        const bool menu = uiAction(b.id), keysRead = keyboardAllowed || (menuKeys && menu);
        if (menu) {
            bool held = false;
            for (u8 k : b.keys) held = held || (k && input.keyDown(k));
            b.heldOver = held && (!keysRead || b.heldOver);
        }
        auto key = [&](size_t i) { return keysRead && !b.heldOver && b.keys[i] && (menu || !taken[b.keys[i]]) && input.keyDown(b.keys[i]); };

        // Keyboard
        if (kind == ActionKind::Button) {
            for (size_t i = 0; i < b.keys.size(); ++i) down = down || key(i);
        } else if (is2D(kind)) {
            for (size_t i = 0; i + 3 < b.keys.size(); i += 4)
                v2 += Vec2{(key(i + 3) ? 1.0f : 0.0f) - (key(i + 2) ? 1.0f : 0.0f), (key(i) ? 1.0f : 0.0f) - (key(i + 1) ? 1.0f : 0.0f)};
        } else {
            for (size_t i = 0; i + 1 < b.keys.size(); i += 2) v += (key(i + 1) ? 1.0f : 0.0f) - (key(i) ? 1.0f : 0.0f);
        }
        usedKeyboard = usedKeyboard || down || v != 0.0f || v2.x != 0.0f || v2.y != 0.0f;

        // Mouse (pixels/wheel notches as is, rate isn't multiplied). Up is +
        if (mouseAllowed)
            for (MouseSource s : b.mouse) {
                switch (s) {
                case MouseSource::Left: down = down || input.mouseDown(MouseButton::Left); break;
                case MouseSource::Right: down = down || input.mouseDown(MouseButton::Right); break;
                case MouseSource::Middle: down = down || input.mouseDown(MouseButton::Middle); break;
                case MouseSource::WheelUp: down = down || input.wheelDelta() > 0.0f; break;
                case MouseSource::WheelDown: down = down || input.wheelDelta() < 0.0f; break;
                case MouseSource::Wheel: mouseV += input.wheelDelta(); break;
                case MouseSource::Move:
                    mouse2 += Vec2{input.mouseDeltaX() * m->mouseScale,
                                   -input.mouseDeltaY() * m->mouseScale * (m->invertMouseY ? -1.0f : 1.0f)};
                    break;
                case MouseSource::MoveX: mouseV += input.mouseDeltaX(); break;
                case MouseSource::MoveY: mouseV -= input.mouseDeltaY(); break;
                }
                usedKeyboard = usedKeyboard || down || mouseV != 0.0f || mouse2.x != 0.0f || mouse2.y != 0.0f;
            }

        // Gamepad
        if (padState.connected)
            for (size_t pi = 0; pi < b.pad.size(); ++pi) {
                const PadName* p = b.pad[pi];
                f32 a = 0.0f;
                Vec2 a2{};
                const bool buttonDown = p->button && (padState.buttons & p->button) && (menu || !(takenButtons & p->button));
                switch (p->analog) {
                case PadAnalog::None: a = buttonDown ? 1.0f : 0.0f; break;
                case PadAnalog::LeftX: a = dead1(padState.leftX, dz); break;
                case PadAnalog::LeftY: a = dead1(padState.leftY, dz); break;
                case PadAnalog::RightX: a = dead1(padState.rightX, dz); break;
                case PadAnalog::RightY: a = dead1(padState.rightY, dz); break;
                case PadAnalog::LeftTrigger: a = dead1(padState.leftTrigger, dz); break;
                case PadAnalog::RightTrigger: a = dead1(padState.rightTrigger, dz); break;
                case PadAnalog::LeftStick: a2 = dead2({padState.leftX, padState.leftY}, dz); break;
                case PadAnalog::RightStick: a2 = dead2({padState.rightX, padState.rightY}, dz); break;
                case PadAnalog::DPad: {
                    const u16 bt = padState.buttons;
                    a2 = {((bt & pad::DPadRight) ? 1.0f : 0.0f) - ((bt & pad::DPadLeft) ? 1.0f : 0.0f),
                          ((bt & pad::DPadUp) ? 1.0f : 0.0f) - ((bt & pad::DPadDown) ? 1.0f : 0.0f)};
                    break;
                }
                }
                if (kind == ActionKind::Button) down = down || buttonDown || (p->analog != PadAnalog::None && a >= kTriggerPressed);
                else if (is2D(kind)) {
                    if (kind == ActionKind::Delta2) a2 = Vec2{a2.x * m->padScale, a2.y * m->padScale * (m->invertPadY ? -1.0f : 1.0f)};
                    v2 += a2 * b.padSign[pi];
                }
                else v += a * b.padSign[pi];
                usedPad = usedPad || buttonDown || a != 0.0f || a2.x != 0.0f || a2.y != 0.0f;
            }

        if (kind == ActionKind::Delta2 && (m->look.x != 0.0f || m->look.y != 0.0f))
            for (const PadName* p : b.pad)
                if (p->analog == PadAnalog::RightStick)
                    mouse2 += Vec2{m->look.x * m->mouseScale, -m->look.y * m->mouseScale * (m->invertMouseY ? -1.0f : 1.0f)};

        // Toggle holds: a press of a `hold` Button switches it on, the next press off
        if (kind == ActionKind::Button && b.def.hold && m->toggleHolds) {
            if (down && !b.rawDown) b.latched = !b.latched;
            b.rawDown = down;
            down = b.latched;
        } else {
            b.rawDown = down;
            b.latched = false;
        }
        b.prevDown = b.down;
        if (kind == ActionKind::Button) {
            b.down = down;
            b.value = down ? 1.0f : 0.0f;
            b.value2 = {};
        } else if (is2D(kind)) {
            v2 = v2 * rate;
            if (kind == ActionKind::Axis2) {
                v2 += mouse2;
                const f32 len = length(v2);
                if (len > 1.0f) v2 = v2 * (1.0f / len); // diagonal keys / stick + keys normalized to length 1
            } else {
                v2 += mouse2;
            }
            b.value2 = v2;
            b.value = 0.0f;
            b.down = v2.x != 0.0f || v2.y != 0.0f;
        } else {
            v = v * rate + mouseV;
            if (kind == ActionKind::Axis) v = std::clamp(v, -1.0f, 1.0f);
            b.value = v;
            b.value2 = {};
            b.down = v != 0.0f;
        }
    }
    m->look = {};
    if (usedPad) m->device = Device::Gamepad;
    else if (usedKeyboard) m->device = Device::KeyboardMouse;
}

void Actions::addLook(Vec2 pixels) { m->look += pixels; }

void Actions::setLookSettings(f32 mouseScale, f32 padScale, bool invertMouseY, bool invertPadY) {
    m->mouseScale = mouseScale;
    m->padScale = padScale;
    m->invertMouseY = invertMouseY;
    m->invertPadY = invertPadY;
}

void Actions::setToggleHolds(bool on) { m->toggleHolds = on; }

void Actions::clear() {
    for (Bound& b : m->actions) {
        b.down = b.prevDown = b.rawDown = b.latched = false;
        b.value = 0.0f;
        b.value2 = {};
    }
}

bool Actions::down(std::string_view action) const {
    const Bound* b = m->find(action);
    return b && b->down;
}
bool Actions::pressed(std::string_view action) const {
    const Bound* b = m->find(action);
    return b && b->down && !b->prevDown;
}
bool Actions::released(std::string_view action) const {
    const Bound* b = m->find(action);
    return b && !b->down && b->prevDown;
}
f32 Actions::axis(std::string_view action) const {
    const Bound* b = m->find(action);
    return b ? b->value : 0.0f;
}
Vec2 Actions::axis2(std::string_view action) const {
    const Bound* b = m->find(action);
    return b ? b->value2 : Vec2{};
}
Device Actions::lastDevice() const { return m->device; }

u32 Actions::count() const { return static_cast<u32>(m->actions.size()); }
const std::string& Actions::id(u32 index) const { return m->actions[index].id; }
const Action& Actions::binding(u32 index) const { return m->actions[index].def; }

bool Actions::setBinding(std::string_view action, const Action& binding) {
    Bound* b = m->find(action);
    if (!b) return false;
    const ActionKind kind = b->def.kind;
    const std::string label = b->def.label;
    b->def = binding;
    b->def.kind = kind; // kind/name are decided by the game
    b->def.label = label;
    std::string warnings;
    parse(*b, &warnings);
    if (!warnings.empty()) MEALKIT_WARN("Input: %s", warnings.c_str());
    return warnings.empty();
}

void Actions::resetBinding(std::string_view action) {
    Bound* b = m->find(action);
    if (!b) return;
    b->def = m->project[static_cast<size_t>(b - m->actions.data())];
    parse(*b, nullptr);
}

u32 Actions::slotCount(u32 index, Source source) const {
    return index < m->actions.size() ? slotsOf(m->actions[index].def, source) : 0u;
}

std::string Actions::entry(u32 index, Source source, u32 slot) const {
    return index < m->actions.size() ? entryOf(m->actions[index].def, source, slot) : std::string();
}

bool Actions::assign(std::string_view action, Source source, u32 slot, std::string_view name, Conflict conflict) {
    Bound* b = m->find(action);
    if (!b || slot >= slotsOf(b->def, source)) return false;
    const bool empty = name.empty() || name == "-";
    const std::string next = empty ? std::string() : canonical(source, name);
    if (!empty && next.empty()) return false;
    const std::string old = entryOf(b->def, source, slot);
    if (old == next) return true;
    if (!empty && conflict != Conflict::Keep && clashEligible(b->def, source)) {
        for (Bound& o : m->actions) {
            if (uiAction(o.id) || !clashEligible(o.def, source)) continue;
            const u32 n = slotsOf(o.def, source);
            for (u32 i = 0; i < n; ++i) {
                if (&o == b && i == slot) continue;
                if (entryOf(o.def, source, i) != next) continue;
                setEntry(o.def, source, i, conflict == Conflict::Swap ? old : std::string());
                parse(o, nullptr);
            }
        }
    }
    setEntry(b->def, source, slot, next);
    std::string warnings;
    parse(*b, &warnings);
    if (!warnings.empty()) MEALKIT_WARN("Input: %s", warnings.c_str());
    return true;
}

bool Actions::hasDuplicate(u32 index, Source source, u32 slot) const {
    if (index >= m->actions.size() || !clashEligible(m->actions[index].def, source) || uiAction(m->actions[index].id)) return false;
    const std::string mine = entryOf(m->actions[index].def, source, slot);
    if (mine.empty()) return false;
    for (u32 j = 0; j < m->actions.size(); ++j) {
        const Bound& o = m->actions[j];
        if (uiAction(o.id) || !clashEligible(o.def, source)) continue;
        const u32 n = slotsOf(o.def, source);
        for (u32 i = 0; i < n; ++i)
            if ((j != index || i != slot) && entryOf(o.def, source, i) == mine) return true;
    }
    return false;
}

bool Actions::saveUser() const {
    if (m->userFile.empty()) return false;
    std::vector<text::Block> changed;
    for (size_t i = 0; i < m->actions.size(); ++i) {
        const Bound& b = m->actions[i];
        if (i < m->project.size() && sameBinding(b.def, m->project[i])) continue;
        reflect::TextFields all;
        reflect::toText(reflect::typeOf<Action>(), &b.def, all);
        text::Block e;
        e.name = b.id;
        for (const auto& f : all)
            if (userField(f.first)) e.fields.push_back(f);
        changed.push_back(std::move(e));
    }
    if (changed.empty()) { // all defaults: delete the file
        if (fileExists(m->userFile)) removeFile(m->userFile);
        m->userTime = 0;
        return true;
    }
    createDirectories(parentDirectory(m->userFile));
    if (!writeTextFile(m->userFile, text::writeBlocks(changed, text::kBindings, "action",
                                                      "Input bindings changed by the player (only these fields override assets/input.bindings).")))
        return false;
    m->userTime = fileWriteTime(m->userFile);
    return true;
}

bool checkBindings(std::string_view source, const std::string& path, std::vector<std::string>& errors) {
    std::vector<text::Block> entries;
    const size_t before = errors.size();
    text::readBlocks(source, text::kBindings, path, "action", entries, errors);
    for (const text::Block& e : entries) {
        Bound b;
        b.id = e.name;
        std::string warnings;
        reflect::fromText(reflect::typeOf<Action>(), &b.def, fieldsOf(e), &warnings);
        parse(b, &warnings);
        size_t start = 0;
        while (start < warnings.size()) {
            const size_t end = warnings.find('\n', start);
            const std::string w = warnings.substr(start, end == std::string::npos ? std::string::npos : end - start);
            if (!w.empty()) errors.push_back(path + ": " + e.name + ": " + w);
            start = end == std::string::npos ? warnings.size() : end + 1;
        }
    }
    return errors.size() == before;
}

} // namespace mealkit::input
