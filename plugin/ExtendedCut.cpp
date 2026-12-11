// The Punisher: Extended Cut (formerly PunisherPad) - controller support and enhancements for The Punisher (2005, PC) - v0.29
// Loads as an .asi through Ultimate ASI Loader (dinput8.dll). Needs SDL3.dll (x86) next to pun.exe.
//
// v0.1 approach (simple, safe, keeps the real mouse working):
//   * right stick  -> added to the game's DirectInput mouse movement (camera / aim)
//   * triggers etc -> mouse buttons / wheel, injected into the game's mouse data
//   * buttons and left stick -> keys, sent through the game's own key-event function
// Everything is mapped in ExtendedCut.ini. Analog movement, analog interrogations, button
// prompts and menus come in later versions once the game's own action functions are hooked.

#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>   // v1.169: renderer log
#include <SDL3/SDL.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdarg>
#include <cstdlib>
#include <cctype>
#include <intrin.h>
#include <string>
#include <vector>
#include <algorithm>
#include "defaults_ini.h"      // v1.168: kDefaultsIni = ExtendedCut_defaults.ini, built in
#include "ec_image.h"         // v1.58: PNG / resize / DXT5 for the costume library

// ---------------------------------------------------------------- logging
static char g_dir[MAX_PATH];        // folder of this .asi (ini + log live here)
static DWORD WINAPI FileInventory(LPVOID);
static FILE* g_log = nullptr;
static void Log(const char* fmt, ...)
{
    if (!g_log) return;
    va_list ap; va_start(ap, fmt); vfprintf(g_log, fmt, ap); va_end(ap);
    fputc('\n', g_log); fflush(g_log);
}

// ---------------------------------------------------------------- config
enum TargetKind { T_NONE, T_KEY, T_MOUSE_BUTTON, T_WHEEL };
struct Target { TargetKind kind = T_NONE; int value = 0; };

static Target ParseTarget(const char* s)
{
    Target t;
    char u[64]; size_t i = 0;
    for (; s[i] && i < sizeof(u) - 1; ++i) u[i] = (char)toupper((unsigned char)s[i]);
    u[i] = 0;
    // trim trailing spaces / comments
    for (char* p = u; *p; ++p) if (*p == ';' || *p == '#') { *p = 0; break; }
    for (int n = (int)strlen(u) - 1; n >= 0 && (u[n] == ' ' || u[n] == '\t'); --n) u[n] = 0;

    if (!u[0] || !strcmp(u, "NONE")) return t;
    if (!strcmp(u, "MOUSE1")) { t.kind = T_MOUSE_BUTTON; t.value = 0; return t; }
    if (!strcmp(u, "MOUSE2")) { t.kind = T_MOUSE_BUTTON; t.value = 1; return t; }
    if (!strcmp(u, "MOUSE3")) { t.kind = T_MOUSE_BUTTON; t.value = 2; return t; }
    if (!strcmp(u, "WHEELUP"))   { t.kind = T_WHEEL; t.value = 120; return t; }
    if (!strcmp(u, "WHEELDOWN")) { t.kind = T_WHEEL; t.value = -120; return t; }

    struct { const char* n; int vk; } names[] = {
        {"SPACE",VK_SPACE},{"ENTER",VK_RETURN},{"ESCAPE",VK_ESCAPE},{"ESC",VK_ESCAPE},{"TAB",VK_TAB},
        {"BACKSPACE",VK_BACK},{"SHIFT",VK_SHIFT},{"LSHIFT",VK_LSHIFT},{"RSHIFT",VK_RSHIFT},
        {"CTRL",VK_CONTROL},{"LCTRL",VK_LCONTROL},{"RCTRL",VK_RCONTROL},{"ALT",VK_MENU},
        {"UP",VK_UP},{"DOWN",VK_DOWN},{"LEFT",VK_LEFT},{"RIGHT",VK_RIGHT},
        {"INSERT",VK_INSERT},{"DELETE",VK_DELETE},{"HOME",VK_HOME},{"END",VK_END},
        {"PAGEUP",VK_PRIOR},{"PAUSE",VK_PAUSE},{"PAGEDOWN",VK_NEXT},{"CAPSLOCK",VK_CAPITAL},
        {"NUMPAD0",VK_NUMPAD0},{"NUMPAD1",VK_NUMPAD1},{"NUMPAD2",VK_NUMPAD2},{"NUMPAD3",VK_NUMPAD3},
        {"NUMPAD4",VK_NUMPAD4},{"NUMPAD5",VK_NUMPAD5},{"NUMPAD6",VK_NUMPAD6},{"NUMPAD7",VK_NUMPAD7},
        {"NUMPAD8",VK_NUMPAD8},{"NUMPAD9",VK_NUMPAD9},
    };
    for (auto& n : names) if (!strcmp(u, n.n)) { t.kind = T_KEY; t.value = n.vk; return t; }
    if (u[0] == 'F' && u[1] >= '1' && u[1] <= '9') {           // F1..F12
        int f = atoi(u + 1);
        if (f >= 1 && f <= 12) { t.kind = T_KEY; t.value = VK_F1 + f - 1; return t; }
    }
    if (!u[1] && ((u[0] >= 'A' && u[0] <= 'Z') || (u[0] >= '0' && u[0] <= '9'))) { t.kind = T_KEY; t.value = u[0]; return t; }
    Log("ini: unknown key name '%s' (ignored)", s);
    return t;
}

// v1.13: readable name of an ini binding the action list does not have (e.g. LB=LCTRL -> "Left Ctrl")
static void TargetText(const Target& t, char* out, int n)
{
    if (t.kind == T_MOUSE_BUTTON) { snprintf(out, n, "Mouse button %d", t.value + 1); return; }
    if (t.kind == T_WHEEL) { snprintf(out, n, "Mouse wheel %s", t.value > 0 ? "up" : "down"); return; }
    if (t.kind != T_KEY) { snprintf(out, n, "Nothing"); return; }
    struct { int vk; const char* n; } names[] = {
        {VK_LCONTROL,"Left Ctrl"},{VK_RCONTROL,"Right Ctrl"},{VK_CONTROL,"Ctrl"},{VK_LSHIFT,"Left Shift"},
        {VK_RSHIFT,"Right Shift"},{VK_SHIFT,"Shift"},{VK_MENU,"Alt"},{VK_SPACE,"Space"},{VK_RETURN,"Enter"},
        {VK_ESCAPE,"Escape"},{VK_TAB,"Tab"},{VK_BACK,"Backspace"},{VK_CAPITAL,"Caps Lock"},{VK_UP,"Up arrow"},
        {VK_DOWN,"Down arrow"},{VK_LEFT,"Left arrow"},{VK_RIGHT,"Right arrow"},{VK_INSERT,"Insert"},
        {VK_DELETE,"Delete"},{VK_HOME,"Home"},{VK_END,"End"},{VK_PRIOR,"Page Up"},{VK_NEXT,"Page Down"},{VK_PAUSE,"Pause"},
    };
    for (auto& k : names) if (k.vk == t.value) { snprintf(out, n, "%s", k.n); return; }
    if (t.value >= VK_F1 && t.value <= VK_F12) { snprintf(out, n, "F%d", t.value - VK_F1 + 1); return; }
    if (t.value >= VK_NUMPAD0 && t.value <= VK_NUMPAD9) { snprintf(out, n, "Numpad %d", t.value - VK_NUMPAD0); return; }
    if ((t.value >= 'A' && t.value <= 'Z') || (t.value >= '0' && t.value <= '9')) { snprintf(out, n, "Key %c", (char)t.value); return; }
    snprintf(out, n, "Key %02X", t.value);
}
static void BindIniHelp(const Target& t, char* out, int n)
{
    char k[48]; TargetText(t, k, sizeof(k));
    snprintf(out, n, "Sends %s (set in ExtendedCut.ini) - left/right picks an action instead", k);
}

// pad buttons we read (SDL naming: SOUTH = A / Cross, EAST = B / Circle, WEST = X / Square, NORTH = Y / Triangle)
enum PadInput {
    P_SOUTH, P_EAST, P_WEST, P_NORTH, P_LB, P_RB, P_LT, P_RT, P_L3, P_R3,
    P_BACK, P_START, P_DUP, P_DDOWN, P_DLEFT, P_DRIGHT,
    P_LS_UP, P_LS_DOWN, P_LS_LEFT, P_LS_RIGHT,
    P_COUNT
};
static const char* kPadNames[P_COUNT] = {
    "A","B","X","Y","LB","RB","LT","RT","L3","R3",
    "Back","Start","DpadUp","DpadDown","DpadLeft","DpadRight",
    "LeftStickUp","LeftStickDown","LeftStickLeft","LeftStickRight",
};

struct Config {
    Target map[P_COUNT];
    Target menuMap[P_COUNT];          // [Menu] overrides used while a menu is open
    Target hostageMap[P_COUNT];       // [Hostage] overrides used while holding a human shield
    Target interMap[P_COUNT];         // v0.11 [Interrogation] overrides used while an interrogation runs
    int   helpKeyScan = 0;            // v0.11 [Settings] HelpKey: the game's Help action is moved from F1 to this key
    int   holsterKeyScan = 0;         // v1.55 [Settings] HolsterKey: added to the game's Holster action (retail PC has none)
    float lookSensX = 900.0f;     // mouse counts per second at full right-stick deflection
    float lookSensY = 600.0f;
    float lookCurve = 2.0f;       // 1 = linear, 2 = finer aim near the centre
    float deadzone  = 0.15f;      // right stick
    float moveDeadzone = 0.35f;   // left stick -> keys threshold
    float triggerThreshold = 0.35f;
    bool  invertY = false;
    float interrogationBoost = 4.0f;   // right stick multiplier during the 4 standard interrogations (choke, gun, punch, face)
    float envInterrogationBoost = 12.0f; // ... during environment interrogations (wood chipper, blowtorch, grinder ...)
    int   keyMethod = 1;               // 1 = send real key messages to the game window, 0 = call the game's key function directly
    int   logKeys = 1;                 // write key events to the log (first 300)
    int   nativeLeftStick = 1;         // feed the left stick to the game's own (console) stick reader
    int   nativeRightStick = 0;        // same for the right stick (0 = right stick stays on the mouse path)
    int   leftStickKeys = 0;           // also send W/A/S/D from the left stick (0 when the native stick works)
    float nativeDeadzone = 0.15f;
    float interrogationCurve = 1.0f;   // response curve during interrogations (1 = linear: half tilt = half force)
    int   logInterrogation = 1;
    int   swapTriggersDual = 1;      // while dual-wielding: RT = right-hand gun, LT = left-hand gun (console)
    float lookScale = 1.0f;          // v0.29: one look sensitivity for the menu (multiplies LookSensitivityX / Y)
    int   consoleStick = 1;          // v0.28: interrogations read the right stick like the PS2 / Xbox (mouse / trackpad still work)
    int   interrogationLeftStick = 1;  // v0.28.1: like the Xbox, the left stick works too (the stick moved last wins)
    int   interrogationNativeStick = 0;  // during interrogations the right stick goes to the console stick reader
                                         // (the interrogation code reads it at 0x4D7308) instead of the mouse        // log mouse/trackpad and stick force during interrogations
    int   invertNativeY = 0;
    int   promptStyle = 4;             // v0.10 [Prompts] Style: 0 Keyboard, 1 Xbox, 2 PlayStation, 3 SteamDeck, 4 Auto
    int   stickPicture = 1;            // v0.10 [Prompts] StickPicture: stick picture instead of W/A/S/D on the interrogation choice
    int   logPrompts = 1;              // v0.10 [Prompts] LogPrompts: log the first 60 button prompts
    int   rumble = 1;                  // v0.14 [Rumble] Enabled
    float rumbleStrength = 1.0f;       // v0.14 [Rumble] Strength (0.0 - 2.0, scales everything)
    int   rumbleWeapons = 1;           // v0.14 [Rumble] Weapons: your shots, per weapon (console force feedback names)
    int   rumbleShake = 1;             // v0.14 [Rumble] Explosions: whenever the game shakes the camera
    int   rumbleMelee = 1;             // v0.14.1 [Rumble] Melee: quick kills, interrogations, punches, kicks
    int   rumbleHits = 1;              // v0.15 [Rumble] Hits: when the Punisher loses health
    float qkFrameRate = 30.0f;         // v0.16 [Rumble] QuickKillFPS: animation frames per second for the kill moment
    float hitMinimum = 1.0f;           // v0.17 [Rumble] HitMinimum: smallest health loss that rumbles
    int   logRumble = 1;               // v0.14 [Rumble] Log: log the first rumbles
} g_cfg;

static void LoadConfig()
{
    char ini[MAX_PATH]; snprintf(ini, sizeof(ini), "%s\\ExtendedCut.ini", g_dir);
    char buf[64];
    for (int i = 0; i < P_COUNT; ++i) {
        GetPrivateProfileStringA("Buttons", kPadNames[i], "", buf, sizeof(buf), ini);
        g_cfg.map[i] = ParseTarget(buf);
        GetPrivateProfileStringA("Menu", kPadNames[i], "", buf, sizeof(buf), ini);
        g_cfg.menuMap[i] = ParseTarget(buf);
        GetPrivateProfileStringA("Hostage", kPadNames[i], "", buf, sizeof(buf), ini);
        g_cfg.hostageMap[i] = ParseTarget(buf);
        GetPrivateProfileStringA("Interrogation", kPadNames[i], "", buf, sizeof(buf), ini);
        g_cfg.interMap[i] = ParseTarget(buf);
    }
    // defaults for menus if the ini has no [Menu] section
    if (g_cfg.menuMap[P_SOUTH].kind == T_NONE) { g_cfg.menuMap[P_SOUTH].kind = T_KEY; g_cfg.menuMap[P_SOUTH].value = VK_RETURN; }
    if (g_cfg.menuMap[P_EAST].kind  == T_NONE) { g_cfg.menuMap[P_EAST].kind  = T_KEY; g_cfg.menuMap[P_EAST].value  = VK_ESCAPE; }
    // v1.80 (user, Nov 25: Extras -> Concept Art / Flashbacks could not change page on the pad): the galleries page with
    // PGDN / PGUP only, and no button sent them. LB = previous page, RB = next page in menus unless [Menu] says otherwise.
    if (g_cfg.menuMap[P_LB].kind == T_NONE) { g_cfg.menuMap[P_LB].kind = T_KEY; g_cfg.menuMap[P_LB].value = VK_PRIOR; }
    if (g_cfg.menuMap[P_RB].kind == T_NONE) { g_cfg.menuMap[P_RB].kind = T_KEY; g_cfg.menuMap[P_RB].value = VK_NEXT; }
    auto F = [&](const char* k, float def) {
        GetPrivateProfileStringA("Settings", k, "", buf, sizeof(buf), ini);
        return buf[0] ? (float)atof(buf) : def;
    };
    g_cfg.lookSensX = F("LookSensitivityX", g_cfg.lookSensX);
    g_cfg.lookSensY = F("LookSensitivityY", g_cfg.lookSensY);
    g_cfg.lookCurve = F("LookCurve", g_cfg.lookCurve);
    g_cfg.deadzone  = F("LookDeadzone", g_cfg.deadzone);
    g_cfg.moveDeadzone = F("MoveDeadzone", g_cfg.moveDeadzone);
    g_cfg.triggerThreshold = F("TriggerThreshold", g_cfg.triggerThreshold);
    g_cfg.invertY = F("InvertY", 0.0f) != 0.0f;
    g_cfg.interrogationBoost = F("InterrogationBoost", g_cfg.interrogationBoost);
    g_cfg.envInterrogationBoost = F("EnvInterrogationBoost", g_cfg.envInterrogationBoost);
    g_cfg.keyMethod = (int)F("KeyMethod", (float)g_cfg.keyMethod);
    g_cfg.logKeys = (int)F("LogKeys", (float)g_cfg.logKeys);
    g_cfg.nativeLeftStick  = (int)F("NativeLeftStick",  (float)g_cfg.nativeLeftStick);
    g_cfg.nativeRightStick = (int)F("NativeRightStick", (float)g_cfg.nativeRightStick);
    g_cfg.leftStickKeys    = (int)F("LeftStickKeys",    (float)g_cfg.leftStickKeys);
    g_cfg.nativeDeadzone   = F("NativeDeadzone", g_cfg.nativeDeadzone);
    g_cfg.invertNativeY    = (int)F("InvertNativeY", (float)g_cfg.invertNativeY);
    g_cfg.interrogationCurve = F("InterrogationCurve", g_cfg.interrogationCurve);
    g_cfg.logInterrogation   = (int)F("LogInterrogation", (float)g_cfg.logInterrogation);
    g_cfg.interrogationNativeStick = (int)F("InterrogationNativeStick", (float)g_cfg.interrogationNativeStick);
    g_cfg.consoleStick = (int)F("InterrogationConsoleStick", (float)g_cfg.consoleStick);
    g_cfg.lookScale = F("LookSensitivity", g_cfg.lookScale);
    g_cfg.interrogationLeftStick = (int)F("InterrogationLeftStick", (float)g_cfg.interrogationLeftStick);
    g_cfg.swapTriggersDual = (int)F("SwapTriggersWhenDualWielding", (float)g_cfg.swapTriggersDual);
    {   // v0.10: button prompts
        GetPrivateProfileStringA("Prompts", "Style", "Auto", buf, sizeof(buf), ini);
        for (char* c = buf; *c; ++c) { if (*c == ';' || *c == ' ' || *c == '\t') { *c = 0; break; } *c = (char)toupper((unsigned char)*c); }
        if      (!strcmp(buf, "KEYBOARD"))    g_cfg.promptStyle = 0;
        else if (!strcmp(buf, "XBOX"))        g_cfg.promptStyle = 1;
        else if (!strcmp(buf, "PLAYSTATION")) g_cfg.promptStyle = 2;
        else if (!strcmp(buf, "STEAMDECK"))   g_cfg.promptStyle = 3;
        else                                  g_cfg.promptStyle = 4;
        g_cfg.stickPicture = (int)GetPrivateProfileIntA("Prompts", "StickPicture", 1, ini);
        g_cfg.logPrompts   = (int)GetPrivateProfileIntA("Prompts", "LogPrompts", 1, ini);
        g_cfg.rumble        = (int)GetPrivateProfileIntA("Rumble", "Enabled", 1, ini);
        g_cfg.rumbleWeapons = (int)GetPrivateProfileIntA("Rumble", "Weapons", 1, ini);
        g_cfg.rumbleShake   = (int)GetPrivateProfileIntA("Rumble", "Explosions", 1, ini);
        g_cfg.rumbleMelee   = (int)GetPrivateProfileIntA("Rumble", "Melee", 1, ini);
        g_cfg.rumbleHits    = (int)GetPrivateProfileIntA("Rumble", "Hits", 1, ini);
        GetPrivateProfileStringA("Rumble", "QuickKillFPS", "30", buf, sizeof(buf), ini);
        g_cfg.qkFrameRate = (float)atof(buf);
        if (g_cfg.qkFrameRate < 5 || g_cfg.qkFrameRate > 120) g_cfg.qkFrameRate = 30;
        GetPrivateProfileStringA("Rumble", "HitMinimum", "1.0", buf, sizeof(buf), ini);
        g_cfg.hitMinimum = (float)atof(buf);
        if (g_cfg.hitMinimum < 0.05f) g_cfg.hitMinimum = 0.05f;
        g_cfg.logRumble     = (int)GetPrivateProfileIntA("Rumble", "Log", 1, ini);
        GetPrivateProfileStringA("Rumble", "Strength", "1.0", buf, sizeof(buf), ini);
        g_cfg.rumbleStrength = (float)atof(buf);
        if (g_cfg.rumbleStrength < 0) g_cfg.rumbleStrength = 0;
        if (g_cfg.rumbleStrength > 2) g_cfg.rumbleStrength = 2;
        GetPrivateProfileStringA("Settings", "HelpKey", "NONE", buf, sizeof(buf), ini);
        Target h = ParseTarget(buf);
        g_cfg.helpKeyScan = h.kind == T_KEY ? -h.value : 0;   // negative = virtual key, converted to a scan code later
        GetPrivateProfileStringA("Settings", "HolsterKey", "H", buf, sizeof(buf), ini);
        Target hk = ParseTarget(buf);
        g_cfg.holsterKeyScan = hk.kind == T_KEY ? -hk.value : 0;
    }
    Log("config loaded from %s", ini);
}

// v1.52: the face fixes of v1.49-v1.51 were REMOVED (user: cutscene lip sync broke on the Deck). The code is in Git
// (commit 5a9459d), the research in notesFACE_RESEARCH.md. This file = v1.49 dev (4347aad) + this version number.
// ---------------------------------------------------------------- v0.8.1: player memory snapshot (to find the dual-wield state)
// Hold L3 + R3 together: the player's data is written to playerdump_N.bin next to the .asi.
static int g_dumpCount = 0;
static void DumpBlock(FILE* f, DWORD addr, DWORD size)
{
    BYTE buf[256];
    for (DWORD o = 0; o < size; o += sizeof(buf)) {
        __try { memcpy(buf, (void*)(addr + o), sizeof(buf)); }
        __except (1) { memset(buf, 0xEE, sizeof(buf)); }
        fwrite(buf, 1, sizeof(buf), f);
    }
}
static void DumpPlayer()
{
    DWORD score = 0, ent = 0;
    __try { score = *(DWORD*)0x7CF804; } __except (1) { score = 0; }
    if (!score) { Log("dump: no player yet"); return; }
    __try { DWORD h = *(DWORD*)(score + 0x2C); ent = ((DWORD (__cdecl*)(DWORD))0x4167C0)(h); } __except (1) { ent = 0; }
    char path[MAX_PATH]; snprintf(path, sizeof(path), "%s\\playerdump_%d.bin", g_dir, ++g_dumpCount);
    FILE* f = fopen(path, "wb");
    if (!f) return;
    DWORD hdr[4] = { 0x504D5544, score, ent, 0 };
    fwrite(hdr, 4, 4, f);
    DumpBlock(f, score, 0x2000);           // player score / control object
    if (ent) DumpBlock(f, ent, 0x3000);    // player entity
    fclose(f);
    Log("dump %d written (score object %08X, entity %08X)", g_dumpCount, score, ent);
}

// Player animation set (entity +0x4C8, from the snapshots): 14 pistol, 15 pistol dual, 16 rifle,
// 17 rifle dual, 18+ other weapons. Dual-wielding = 15 or 17.
static int PlayerAnimSet()
{
    __try {
        DWORD score = *(DWORD*)0x7CF804;
        if (!score) return -1;
        DWORD ent = ((DWORD (__cdecl*)(DWORD))0x4167C0)(*(DWORD*)(score + 0x2C));
        if (!ent) return -1;
        return *(int*)(ent + 0x4C8);
    } __except (1) { return -1; }
}
// built-in sets 2-7 = "using shield melee/pistol", "human shield melee/pistol/rifle/russian" = holding a hostage
// (the log prints the exact set number so this can be narrowed down)
static bool g_holdingHostage = false;

static bool PlayerDualWielding()
{
    DWORD ent = 0;
    __try {
        DWORD score = *(DWORD*)0x7CF804;
        if (!score) return false;
        ent = ((DWORD (__cdecl*)(DWORD))0x4167C0)(*(DWORD*)(score + 0x2C));
        if (!ent) return false;
        int set = *(int*)(ent + 0x4C8);
        return set == 15 || set == 17;
    } __except (1) { return false; }
}

static LONG WINAPI CrashFilter(EXCEPTION_POINTERS* ep);
// ---------------------------------------------------------------- pad state (SDL3)
static bool g_sdlReady = false, g_sdlOk = false;
static DWORD g_lastChoiceRead = 0;   // last time the interrogation-choice HUD (0x464A1E) read the sticks
static SDL_Gamepad* g_pad = nullptr;
static void UpdateMenuDirections();      // v1.48: the Extended menu also runs without a controller (keyboard)
static void EnhUpdate();
// v1.48 keyboard Extended menu: [Enhancements] KeyboardKey opens it while paused in a level; inside it the window
// procedure turns keys into menu presses (arrows / W A S D, Enter / Space, Esc / Backspace, Q / E, Page Up / Down,
// Tab / Shift+Tab, R / Delete). Controllers work as before - both can be used.
enum { KB_UP, KB_DOWN, KB_LEFT, KB_RIGHT, KB_A, KB_B, KB_X, KB_LB, KB_RB, KB_LT, KB_RT, KB_N };
static int  g_menuKeyVk = VK_F2;
static volatile LONG g_kbPress[KB_N];
static bool g_kbUsed = false;            // last menu input came from the keyboard: the button lines show keys
// v1.151 mouse in the Extended menu (B5 layout): the game's DirectInput mouse moves our own cursor (works in full
// screen + on the Deck trackpad), hover highlights a row, left click = select / change, click on the value's left or
// right half = < / >, click a tab = that page, wheel = up / down, right click = close. [Enhancements] MenuMouse / MouseSpeed
static int   g_menuMouse = 1;
static float g_menuMouseSpeed = 1.0f;
static volatile LONG g_mcDx = 0, g_mcDy = 0, g_mcWheel = 0, g_mcLeft = 0, g_mcRight = 0;
static float g_mcX = 640.0f, g_mcY = 400.0f;   // cursor in design coordinates (1280 x 800)
static bool  g_mcShow = false;                  // the mouse moved since the menu opened: cursor drawn, hover active
static bool  g_mcUsed = false;                  // last menu input was the mouse (the button line shows mouse help)
struct McRow { int k, x0, y0, x1, y1, vx0, vw; };   // v1.152: rectangles in design coordinates (1280 x 800)
static McRow g_mcRow[40]; static int g_mcRowN = 0;
struct McTab { int p, x0, y0, x1, y1; };
static McTab g_mcPage[16]; static int g_mcPageN = 0;
static void McAddRow(int k, int x0, int y0, int x1, int y1, int vx0 = 0, int vw = 0) { if (g_mcRowN < 40) g_mcRow[g_mcRowN++] = { k, x0, y0, x1, y1, vx0, vw }; }
static void B5Cursor();   // v1.152: drawn by both menu layouts
static void McAddTab(int p, int x0, int y0, int x1, int y1) { if (g_mcPageN < 16) g_mcPage[g_mcPageN++] = { p, x0, y0, x1, y1 }; }
static float g_b5k = 1.0f, g_b5ky = 1.0f;   // B5 layout scale (window / 1280 x 800), set when it is drawn
static bool  g_mcLayoutOk = false;              // the B5 layout was drawn (hit areas are valid)
static int g_padType = 0;            // SDL_GamepadType of the connected pad (v0.10, for the prompt style)
static bool g_down[P_COUNT];
static bool g_wheelPrev[P_COUNT];   // wheel "click" edges (sent once per press)
static bool g_mouseSent[P_COUNT];   // last mouse-button state sent in buffered data
static float g_rx = 0, g_ry = 0;          // processed right stick, -1..1
static float g_rxLin = 0, g_ryLin = 0;    // right stick after deadzone only (linear)
static LARGE_INTEGER g_qpf, g_lastUpdate;
static DWORD g_lastScan = 0;
static bool  g_raw[P_COUNT];         // v0.20: pad buttons before the menu mask (the enhancements menu reads these)
static bool  g_padIgnore[P_COUNT];   // v0.20: buttons held when the menu opened/closed - ignored until released
static bool  g_enhOpen = false;
static bool  g_photo = false;           // v0.41: photo mode (free camera, frozen game)
// v1.21: photo mode from the KEYBOARD ([Photo] Key=F9): the key turns it on / off without a controller. While it is on:
// W A S D move, E / Q up / down, mouse or arrow keys look, Shift fast, Ctrl slow, mouse wheel / Page Up / Page Down
// zoom, F freeze on / off, Enter save the camera to the log, Backspace (or the key) leave. Esc still pauses.
static int   g_photoKeyVk = VK_F9;
// v1.29 (Deck: photo mode -> pause -> Back (in-game menu) = the menu froze, force close): going from the pause screen to
// the in-game menu un-pauses for an instant, and photo mode put its freeze (time x1000) back on right then. Now photo
// mode counts as "paused" while the game is paused, a game menu is open, or less than 0.6 s after either.
static DWORD g_photoPauseSeen = 0;
static bool  g_menuActiveFwd();
static bool PhotoHeld()
{
    if (*(volatile BYTE*)0x736109 || g_menuActiveFwd()) { g_photoPauseSeen = GetTickCount(); return true; }
    return GetTickCount() - g_photoPauseSeen < 600;
}
static volatile int g_phMx = 0, g_phMy = 0, g_phMw = 0;   // mouse movement collected for the photo camera
static void EcHookWindow();
static bool PhotoKey(int vk)
{
    if (!vk) return false;
    HWND w = GetForegroundWindow(); DWORD pid = 0;
    if (w) GetWindowThreadProcessId(w, &pid);
    return pid == GetCurrentProcessId() && (GetAsyncKeyState(vk) & 0x8000) != 0;
}
static void  PhotoFrame();
static void  HudToggleFrame();
static void  CoatLiveTick();          // v1.156
// v0.42: Display page - resolution for the next start (written to the widescreen fix's ini)
struct ResChoice { const char* name; int w, h; };
static const ResChoice kRes[] = { { "Leave as is", 0, 0 }, { "Auto (screen size)", -1, -1 }, { "1280x720", 1280, 720 },
    { "1280x800", 1280, 800 }, { "1366x768", 1366, 768 }, { "1600x900", 1600, 900 }, { "1920x1080", 1920, 1080 },
    { "1920x1200", 1920, 1200 }, { "2560x1440", 2560, 1440 }, { "2560x1600", 2560, 1600 }, { "3840x2160", 3840, 2160 } };
static const int kResCount = 11;
static int   g_resIdx = 0, g_resSaved = 0;       // [Display] Resolution
static void  ResolutionSave();
static void  ResolutionStartupCheck(const char* ourIni);
static bool  g_enhFromOptions = false;   // v0.31: opened from the game's Options list (pause or main menu)
static bool  g_showLayout = false;       // v0.33: full-screen controller layout picture (pause_controller.tga)
static int   g_betaPausePic = 0;         // v0.50.9: [Beta] PauseControllerPicture - the picture IS the plain pause screen
static bool  g_pausePicLoaded = false;   // v0.50.9: int-pause.peg loaded for the pause screen
static int   g_betaDigitalAmmo = 0;      // v0.33: [Beta] DigitalAmmo - ammo counter in the unused digital_small font
static float g_digitalScale = 1.15f;     // v0.88: [Beta] DigitalAmmoScale - size of the digital counters (0 = game's draw)
static int   g_betaComboHud = 0;         // v0.34: [Beta] ComboHud - 2004 "TOTAL / COMBO / BODY COUNT" score display
static int   g_betaComboSplash = 1;      // v0.34.5: [Beta] ComboHudSplash - faint black ink bar behind it
// v0.35: weapon upgrades. The bought upgrades Scope / Silencer / Grenade Launcher / Extended Magazine attach to every
// weapon that supports them, for good. These switches decide per add-on whether it is attached (On = retail).
static int   g_modAllow[4] = { 1, 1, 1, 1 };   // [Weapons] AttachScope, AttachSilencer, AttachGrenadeLauncher, AttachExtendedMagazine
static int   g_hudM16GL = 1;                   // v0.37: [Beta] M16LauncherIcon (was [Weapons]) - HUD shows the M16 + M203 picture when it has one
static int   g_betaLifebar = 0;               // v0.38: [Beta] Lifebar2004 - striped 2004 enemy lifebar (hs_lifebar_2004.tga)
static int   g_betaTargetIcon = 0;             // v0.37: [Beta] TargetHostageIcon - 2004 target-cutout hostage icon instead of ws_human_shield
static BYTE  g_skipText = 0;             // v0.31: 1 = hide the game's menu text this call      // v0.20: enhancements menu open -> the pad talks only to the menu
static DWORD g_frameNo = 0;          // v0.20: counts mouse polls (one per frame)

static float Axis(SDL_GamepadAxis a) { return g_pad ? SDL_GetGamepadAxis(g_pad, a) / 32767.0f : 0.0f; }
static bool  Btn(SDL_GamepadButton b) { return g_pad && SDL_GetGamepadButton(g_pad, b); }

static void PhotoExit();
extern int g_devLogBones;
// ---------------------------------------------------------------- v1.150: walk key (keyboard)
// Viewer idea (Dec 5, "walk by holding ALT like in GTA"): keys are all-or-nothing, so keyboard players could only run.
// While the walk key is held (default Left Alt, [Controls] WalkKey = virtual-key code, 0 = off) the movement keys
// (W A S D and the arrows) stop reaching the game and the plugin moves the Punisher with a half-tilted left stick
// instead (Hook_ReadStick, stick 0, [Settings] WalkTilt = 0.35 (user test Dec 6: 0.45 = light jog, 0.35 = slow walk)). The game
// then plays its own walk (console movement code). Releasing the walk key gives the held keys back (running again).
// Alt itself is kept from the game and from Windows (no window-menu focus on release).
static int   g_walkEnabled = 1;               // menu toggle ([Settings] WalkKeyOn)
static int   g_walkKeyVk = VK_LMENU;
static float g_walkTilt = 0.35f;
static bool  g_walkActive = false;            // walk key held in a running level (keys are being swallowed)
static bool  g_walkOn = false;                // a direction is held: Hook_ReadStick feeds g_walkX / g_walkY
static float g_walkX = 0, g_walkY = 0;
static int   g_walkTest = 0;                  // [Developer] WalkKeyTest=N: self test N s after a level starts
static const int kWalkVk[8] = { 'W', 'A', 'S', 'D', VK_UP, VK_LEFT, VK_DOWN, VK_RIGHT };
static bool WalkVkDown(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }
static bool WalkIsMoveKey(WPARAM w) { for (int v : kWalkVk) if ((int)w == v) return true; return false; }
static bool WalkIsKey(WPARAM w)
{
    if (!g_walkKeyVk || !g_walkEnabled) return false;
    if ((int)w == g_walkKeyVk) return true;
    if (w == VK_MENU && (g_walkKeyVk == VK_LMENU || g_walkKeyVk == VK_RMENU)) return true;
    if (w == VK_CONTROL && (g_walkKeyVk == VK_LCONTROL || g_walkKeyVk == VK_RCONTROL)) return true;
    if (w == VK_SHIFT && (g_walkKeyVk == VK_LSHIFT || g_walkKeyVk == VK_RSHIFT)) return true;
    return false;
}
static int  VkToScan(int vk);
static void GameKeyEvent(int scan, int down);
static void EcHookWindow();
// window messages: true = keep this one from the game
static bool WalkSwallow(UINT m, WPARAM w)
{
    if (!g_walkKeyVk || !g_walkEnabled) return false;
    bool key = m == WM_KEYDOWN || m == WM_SYSKEYDOWN || m == WM_KEYUP || m == WM_SYSKEYUP;
    if (key && WalkIsKey(w) && (m == WM_KEYDOWN || m == WM_SYSKEYDOWN || m == WM_SYSKEYUP)) return true;   // Alt never reaches the game / Windows
    if (m == WM_SYSCOMMAND && (w & 0xFFF0) == SC_KEYMENU) return true;                               // no window-menu focus
    if (g_walkActive && (m == WM_KEYDOWN || m == WM_SYSKEYDOWN) && WalkIsMoveKey(w)) return true;
    if (m == WM_SYSKEYDOWN && WalkIsMoveKey(w)) return true;   // Alt + W etc. are SYSKEYs: never give them to the game
    return false;
}
static void WalkKeyTick()
{
    bool level = (*(volatile BYTE*)0x759BDC & 1) != 0 && !*(volatile BYTE*)0x736109;
    HWND fg = GetForegroundWindow(); DWORD pid = 0; if (fg) GetWindowThreadProcessId(fg, &pid);
    bool focus = pid == GetCurrentProcessId();
    if (g_walkEnabled && g_walkKeyVk && level && focus) EcHookWindow();
    bool want = g_walkEnabled && g_walkKeyVk && level && focus && !g_enhOpen && !g_photo && WalkVkDown(g_walkKeyVk);
    if (want != g_walkActive) {
        g_walkActive = want;
        for (int v : kWalkVk) if (WalkVkDown(v)) GameKeyEvent(VkToScan(v), want ? 0 : 1);   // hand the held keys over
        static int nl = 0; if (nl < 20) { ++nl; Log("walk key: %s", want ? "walking (movement keys -> half stick)" : "released (keys back)"); }
    }
    float x = 0, y = 0;
    if (g_walkActive) {
        x = (WalkVkDown('D') || WalkVkDown(VK_RIGHT) ? 1.0f : 0.0f) - (WalkVkDown('A') || WalkVkDown(VK_LEFT) ? 1.0f : 0.0f);
        y = (WalkVkDown('S') || WalkVkDown(VK_DOWN) ? 1.0f : 0.0f) - (WalkVkDown('W') || WalkVkDown(VK_UP) ? 1.0f : 0.0f);
    }
    // [Developer] WalkKeyTest=N: N s into a level, 2 s forward at the walk tilt, then 2 s forward with the W key; logs both
    static DWORD t0 = 0; static int phase = -1; static float sp[3];
    if (g_walkTest && level) {
        if (!t0) t0 = GetTickCount();
        DWORD e = *(volatile DWORD*)0x6B70FC; float p[3] = {0};
        __try { if (e) memcpy(p, (void*)(e + 0x1C), 12); } __except (1) {}
        int ms = (int)(GetTickCount() - t0) - g_walkTest * 1000;
        int ph = ms < 0 ? -1 : ms < 2000 ? 0 : ms < 2500 ? 1 : ms < 4500 ? 2 : 3;
        if (ph != phase) {
            float dx = p[0] - sp[0], dz = p[2] - sp[2];
            if (phase == 0) Log("walk test: walk (stick %.2f) moved %.2f m in 2 s", g_walkTilt, sqrtf(dx * dx + dz * dz));
            if (phase == 2) { Log("walk test: run (W key) moved %.2f m in 2 s", sqrtf(dx * dx + dz * dz)); GameKeyEvent(VkToScan('W'), 0); }
            if (ph == 2) GameKeyEvent(VkToScan('W'), 1);
            memcpy(sp, p, 12); phase = ph;
        }
        if (ph == 0) { x = 0; y = -1.0f; }
    } else if (!level) { t0 = 0; phase = -1; }
    float m = sqrtf(x * x + y * y);
    g_walkOn = m > 0;
    if (g_walkOn) { g_walkX = x / m * g_walkTilt; g_walkY = y / m * g_walkTilt; }
}
static void BcIconRefresh();   // v0.90 (black Colt HUD pictures)
static void PadUpdate()
{
    __try { CoatLiveTick(); } __except (1) {}   // v1.156: Coat length changes at once
    if (!g_sdlReady) {
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
        g_sdlReady = true;
        if (!SDL_Init(SDL_INIT_GAMEPAD)) { Log("SDL_Init failed: %s", SDL_GetError()); return; }
        SDL_SetGamepadEventsEnabled(false);   // we poll; no event queue needed
        g_sdlOk = true; Log("SDL3 ready (%d.%d.%d)", SDL_MAJOR_VERSION, SDL_MINOR_VERSION, SDL_MICRO_VERSION);
    }
    if (!g_sdlOk) return;
    {   // every 30 s: keep the crash reporter installed (the game may replace it) and log a heartbeat
        static DWORD beat = 0;
        if (GetTickCount() - beat > 30000) {
            beat = GetTickCount();
            SetUnhandledExceptionFilter(CrashFilter);
            float hp = -1, hp2 = -1;
            __try { DWORD e = *(volatile DWORD*)0x6B70FC; if (e) { hp = *(volatile float*)(e + 0x288); hp2 = *(volatile float*)(e + 0xD8); } } __except (1) {}
            Log("alive (interrogation %08lX, hostage %d, health %.1f / %.1f)", *(volatile DWORD*)0x7E2DBC, (int)g_holdingHostage, hp, hp2);
        }
    }
    SDL_UpdateGamepads();

    if (g_pad && !SDL_GamepadConnected(g_pad)) { Log("controller disconnected"); SDL_CloseGamepad(g_pad); g_pad = nullptr; }
    if (!g_pad && GetTickCount() - g_lastScan > 1000) {
        g_lastScan = GetTickCount();
        int n = 0; SDL_JoystickID* ids = SDL_GetGamepads(&n);
        if (ids && n > 0) {
            g_pad = SDL_OpenGamepad(ids[0]);
            if (g_pad) {
                g_padType = (int)SDL_GetGamepadType(g_pad);
                Log("controller connected: %s (type %d)", SDL_GetGamepadName(g_pad), g_padType);
            }
        }
        SDL_free(ids);
    }

    WalkKeyTick();                                            // v1.150
    memset(g_down, 0, sizeof(g_down));
    memset(g_raw, 0, sizeof(g_raw));
    if (!g_pad && g_photo && !g_photoKeyVk) PhotoExit();      // v0.50.1: pad gone - leave photo mode (else the game stays frozen)
    if (!g_pad) { g_rx = g_ry = 0; g_rxLin = g_ryLin = 0; if (g_photoKeyVk) PhotoFrame(); UpdateMenuDirections(); EnhUpdate(); return; }   // v1.48: + keyboard menu

    g_down[P_SOUTH] = Btn(SDL_GAMEPAD_BUTTON_SOUTH);
    g_down[P_EAST]  = Btn(SDL_GAMEPAD_BUTTON_EAST);
    g_down[P_WEST]  = Btn(SDL_GAMEPAD_BUTTON_WEST);
    g_down[P_NORTH] = Btn(SDL_GAMEPAD_BUTTON_NORTH);
    g_down[P_LB]    = Btn(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
    g_down[P_RB]    = Btn(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
    g_down[P_L3]    = Btn(SDL_GAMEPAD_BUTTON_LEFT_STICK);
    g_down[P_R3]    = Btn(SDL_GAMEPAD_BUTTON_RIGHT_STICK);
    g_down[P_BACK]  = Btn(SDL_GAMEPAD_BUTTON_BACK);
    g_down[P_START] = Btn(SDL_GAMEPAD_BUTTON_START);
    g_down[P_DUP]   = Btn(SDL_GAMEPAD_BUTTON_DPAD_UP);
    g_down[P_DDOWN] = Btn(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
    g_down[P_DLEFT] = Btn(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
    g_down[P_DRIGHT]= Btn(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
    g_down[P_LT]    = Axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER)  > g_cfg.triggerThreshold;
    g_down[P_RT]    = Axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > g_cfg.triggerThreshold;

    {
        int set = PlayerAnimSet();
        bool h = set >= 2 && set <= 7;
        if (h != g_holdingHostage) { Log("hostage %s (animation set %d)", h ? "held" : "released", set); g_holdingHostage = h; }
    }
    if (g_cfg.swapTriggersDual) {
        static bool wasDual = false;
        bool dual = PlayerDualWielding();
        if (dual != wasDual) { Log("dual-wield %s", dual ? "on (triggers swapped)" : "off"); wasDual = dual; }
        if (dual && !g_enhOpen) { bool t = g_down[P_LT]; g_down[P_LT] = g_down[P_RT]; g_down[P_RT] = t; }   // v1.09: never in the menu (LT up / RT down)
    }

    static bool dumpHeld = false;
    bool dumpNow = g_down[P_L3] && g_down[P_R3];
    if (g_devLogBones && dumpNow && !dumpHeld) DumpPlayer();   // v0.50.1: only with developer logging on
    dumpHeld = dumpNow;

    float lx = Axis(SDL_GAMEPAD_AXIS_LEFTX), ly = Axis(SDL_GAMEPAD_AXIS_LEFTY);
    // W/A/S/D from the left stick: always if configured, otherwise only while the interrogation-choice
    // HUD is up (it reads the sticks for its picture, but the PC picks the interrogation from W/A/S/D)
    bool choice = GetTickCount() - g_lastChoiceRead < 250;
    static bool wasChoice = false;
    if (choice != wasChoice) { Log("interrogation choice %s", choice ? "shown" : "gone"); wasChoice = choice; }
    if (g_cfg.leftStickKeys || !g_cfg.nativeLeftStick || choice) {
        g_down[P_LS_UP]    = ly < -g_cfg.moveDeadzone;
        g_down[P_LS_DOWN]  = ly >  g_cfg.moveDeadzone;
        g_down[P_LS_LEFT]  = lx < -g_cfg.moveDeadzone;
        g_down[P_LS_RIGHT] = lx >  g_cfg.moveDeadzone;
    }

    // right stick: radial deadzone + response curve
    float x = Axis(SDL_GAMEPAD_AXIS_RIGHTX), y = Axis(SDL_GAMEPAD_AXIS_RIGHTY);
    float mag = sqrtf(x * x + y * y);
    if (mag <= g_cfg.deadzone) { g_rx = g_ry = 0; g_rxLin = g_ryLin = 0; }
    else {
        float m = (fminf(mag, 1.0f) - g_cfg.deadzone) / (1.0f - g_cfg.deadzone);
        g_rxLin = x / mag * m; g_ryLin = y / mag * m;
        m = powf(m, g_cfg.lookCurve);
        g_rx = x / mag * m; g_ry = y / mag * m;
    }

    // v0.20: the enhancements menu takes the pad while it is open; buttons still held from opening /
    // closing it are ignored until released (B that closed the menu must not dodge or pick something up)
    memcpy(g_raw, g_down, sizeof(g_down));
    for (int i = 0; i < P_COUNT; ++i) {
        if (!g_padIgnore[i]) continue;
        if (g_raw[i]) g_down[i] = false; else g_padIgnore[i] = false;
    }
    if (g_enhOpen) { memset(g_down, 0, sizeof(g_down)); g_rx = g_ry = g_rxLin = g_ryLin = 0; }
    HudToggleFrame();                      // v0.50.5: LB + D-pad = HUD on / off ([Developer] HudToggle)
    PhotoFrame();                         // v0.41: L3 + R3 photo mode (takes the pad while on)
    BcIconRefresh();                      // v0.90: black Colt HUD pictures (every 1.5 s)
    if (g_photo && !PhotoHeld()) {                        // v1.19: Start still pauses; paused = the menu gets the pad
        bool st = g_down[P_START];
        memset(g_down, 0, sizeof(g_down)); g_rx = g_ry = g_rxLin = g_ryLin = 0;
        g_down[P_START] = st;
    }
}

// ---------------------------------------------------------------- v0.41: photo mode
// The game camera is a fixed object at 0x67AB50: position 0x67AB6C (x, y, z), orientation 0x67AB78 (3 x 3 floats,
// rows right / up / forward, y up) - the address ermaccer's Punisher Menu free camera uses. The 3rd-person camera
// update (0x405A55..0x405A7B) writes the position (0x405A60 / 0x405A66 / 0x405A78, NOPed like ermaccer does) and copies
// 9 floats of orientation from a stack buffer with rep movsd; "lea esi,[esp+0xAC]" at 0x405A71 is replaced by
// "mov esi, g_photoRot" so the game itself copies OUR orientation every frame. Freeze = time scale 0x6769FC very high.
// Controls: left stick move, right stick look, LT / RT down / up, LB slow, RB fast, Y freeze on / off,
// L3 + R3 or B = exit. HUD hidden (0x736738). (L3 + R3 also writes the old DumpPlayer log line - harmless.)
static DWORD g_placeStart = 0; static int g_placeStep = 4;
static bool InterrogationActiveForPhoto();
// v0.49.4: measure where the game REALLY puts the Punisher and his victim (altar pose work): entity +0x1C pos,
// +0x28 3x3 orientation (rows right / up / forward); victim = handle at Punisher +0x878 (+0x87C) -> 0x4A8D20.
// v0.49.5: every bone of an entity as the game draws it. mesh = [ent+0x94]; 0x529800(mesh) evaluates the pose
// (cached per frame); bone matrices [mesh+8]: N x 3x4 (stride 0x30, rows +0 / +0xC / +0x18, translation +0x24) in the
// entity's MODEL space; skeleton [mesh+0x474], N = [skel+0x48] + [skel+0x4C], bone records [skel+0x50] stride 0x88,
// name at +0x6C (24 chars). Model -> world: x*right + y*up + z*fwd + ent pos (ent +0x28 rows, +0x1C).
static void LogBones(const char* who, DWORD ent, const char* why)
{
    __try {
        DWORD mesh = *(volatile DWORD*)(ent + 0x94);
        if (!mesh) { Log("BONES %s %s: no mesh", why, who); return; }
        ((void (__cdecl*)(DWORD))0x529800)(mesh);
        DWORD skel = *(volatile DWORD*)(mesh + 0x474);
        DWORD mats = *(volatile DWORD*)(mesh + 8);
        if (!skel || !mats) { Log("BONES %s %s: no skeleton / matrices", why, who); return; }
        int n = *(volatile int*)(skel + 0x48) + *(volatile int*)(skel + 0x4C);
        DWORD recs = *(volatile DWORD*)(skel + 0x50);
        if (n <= 0 || n > 80) { Log("BONES %s %s: bone count %d?", why, who, n); return; }
        for (int i = 0; i < n; ++i) {
            volatile float* m = (volatile float*)(mats + 0x30 * i);
            char name[25] = {};
            if (recs) for (int k = 0; k < 24; ++k) { char c = *(volatile char*)(recs + 0x88 * i + 0x6C + k); name[k] = c; if (!c) break; }
            Log("BONES %s %s %2d %-22s pos %.4f %.4f %.4f | rot %.3f %.3f %.3f / %.3f %.3f %.3f / %.3f %.3f %.3f",
                why, who, i, name, m[9], m[10], m[11], m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8]);
        }
    } __except (1) { Log("BONES %s %s: read failed", why, who); }
}
static void LogPairPlacement(const char* why)
{
    __try {
        DWORD p = *(volatile DWORD*)0x6B70FC;
        if (!p) return;
        volatile float* pp = (volatile float*)(p + 0x1C);
        volatile float* pr = (volatile float*)(p + 0x28);
        Log("PLACEMENT %s: punisher pos %.4f %.4f %.4f | rot %.4f %.4f %.4f / %.4f %.4f %.4f / %.4f %.4f %.4f", why,
            pp[0], pp[1], pp[2], pr[0], pr[1], pr[2], pr[3], pr[4], pr[5], pr[6], pr[7], pr[8]);
        LogBones("punisher", p, why);
        for (int k = 0; k < 2; ++k) {
            DWORD h = *(volatile DWORD*)(p + 0x878 + 4 * k);
            DWORD o = h ? ((DWORD (__cdecl*)(DWORD))0x4A8D20)(h) : 0;
            if (!o) continue;
            volatile float* vp = (volatile float*)(o + 0x1C);
            volatile float* vr = (volatile float*)(o + 0x28);
            float d[3] = { vp[0] - pp[0], vp[1] - pp[1], vp[2] - pp[2] };
            float lx = d[0] * pr[0] + d[1] * pr[1] + d[2] * pr[2];
            float ly = d[0] * pr[3] + d[1] * pr[4] + d[2] * pr[5];
            float lz = d[0] * pr[6] + d[1] * pr[7] + d[2] * pr[8];
            Log("PLACEMENT %s: victim(+0x%X) pos %.4f %.4f %.4f | rot %.4f %.4f %.4f / %.4f %.4f %.4f / %.4f %.4f %.4f | in Punisher space %.4f %.4f %.4f",
                why, 0x878 + 4 * k, vp[0], vp[1], vp[2], vr[0], vr[1], vr[2], vr[3], vr[4], vr[5], vr[6], vr[7], vr[8], lx, ly, lz);
            if (k == 0) LogBones("victim", o, why);
        }
    } __except (1) { Log("PLACEMENT %s: read failed", why); }
}
static float g_photoRot[9];
static float g_photoPos[3], g_photoYaw = 0, g_photoPitch = 0;
// v1.64: TRUE freeze (user: the x1000 slow motion makes ragdolls float and shoot up into the sky - the physics
// solver divides by the tiny time step). The game's frame 0x45E5D0 runs the whole world update 0x45E080 ("Other
// Simulation": AI, physics, particles, animation, camera 0x406C90) only when not paused, and keeps rendering; the
// pause screen's dim is only its picture pause_bg.tga (0x461D50). 0x45E080 starts with "call 0x461CC0" (is paused):
// that call goes to Hook_SimPaused, which says "paused" while photo mode is frozen - after running the camera update
// itself - so the world stops dead (bodies mid-fall, blood in the air) with no menu and no dim. The game clocks are
// held like the pause does (0x524D20 / 0x525B30 inc the counters 0x9454A0 / 0xBC5D90). Frame step: D-pad right / "."
// runs ONE world update; held > 0.4 s it keeps running (normal speed). [Photo] Freeze=1 (0 = the old slow motion).
static int   g_photoTrueFreeze = 1;
static int   g_photoStepFrames = 0;
static bool  g_photoClocksHeld = false;
static bool  g_photoFreeze = true;
// v1.148 (user, Dec 5: sound effects and voices kept playing in photo mode): while the world is frozen the game's own
// sound pause is on - 0x53A810(1, -1), the call the pause screen makes (0x461BFC; counted, so the real pause on top
// of photo mode nests: [0xE60874]). Off again with 0x53A810(0, -1). [Photo] PauseSounds=1.
static int   g_photoPauseSounds = 1;
static bool  g_photoSoundsHeld = false;
static bool  g_photoStepHeld = false;      // v1.149: D-pad right / "." held = the world steps or plays -> sounds play too
static void PhotoPauseSounds(bool on)
{
    if (on && (!g_photoPauseSounds || g_photoStepHeld)) on = false;
    if (on == g_photoSoundsHeld) return;
    __try { ((void (__cdecl*)(char, int))0x53A810)(on ? 1 : 0, -1); g_photoSoundsHeld = on; } __except (1) {}
}

static void PhotoHoldClocks(bool on)
{
    if (on == g_photoClocksHeld) { PhotoPauseSounds(on); return; }   // v1.148: also follows the menu option at once
    __try {
        if (on) { ((void (__cdecl*)())0x524D20)(); ((void (__cdecl*)())0x525B30)(); }
        else    { ((void (__cdecl*)())0x524D30)(); ((void (__cdecl*)())0x525B40)(); }
        g_photoClocksHeld = on;
    } __except (1) {}
    PhotoPauseSounds(on);                                       // v1.148
}
static char __cdecl Hook_SimPaused()
{
    char paused = ((char (__cdecl*)())0x461CC0)();
    if (paused || !g_photo || !g_photoFreeze || !g_photoTrueFreeze) return paused;
    if (g_photoStepFrames > 0) { --g_photoStepFrames; return 0; }
    __try { ((void (__cdecl*)())0x406C90)(); } __except (1) {}    // the camera still updates (photo camera applied there)
    return 1;
}
static DWORD g_photoEnt = 0;            // v1.19: the player entity when photo mode started (a new one = level restarted)
// v1.165 (user: Restart checkpoint in photo mode = Frank floats until photo mode is left): a checkpoint restart keeps
// the SAME player entity, so the check above missed it. Every level / checkpoint load sets up the player's outfit
// (0x495A4A, our OutfitPick) - it counts loads; photo mode ends when the count changes.
static volatile LONG g_playerLoads = 0;
static LONG g_photoLoads = 0;
// v0.49 camera tool (altar camera): X = save the camera to the log, D-pad up / down = lens zoom (FOV).
// FOV: global float 0x61F930 (set from the scene's +0x214, 60.0), copied to the camera block 0x67AEFC at 0x406E63.
// v0.49.1: the FOV the camera USES is camera +0x214 = 0x67AD64 (0x40741F blends 0x67AEFC -> 0x67AF00 into it);
// during an interrogation the 3rd-person code (our patched rotation copy) does not run -> write the rotation
// 0x67AB78 directly every frame too. Right stick up = look up (v0.41 was inverted), slower move / turn.
static float g_photoFov = 60.0f, g_photoFovSaved = 60.0f, g_photoFovSaved2 = 60.0f;
static bool  g_photoFovChanged = false;
static int   g_photoSaves = 0, g_photoOverrides = 0;
static void LogQkPlacement(const float* cam, const float* fwd);   // v1.118
// v0.49.2: photo mode options ([Photo] in the ini, Developer page)
static float g_photoMoveSpeed = 1.2f, g_photoTurnSpeed = 1.0f;
static int   g_photoInvertY = 0;
static DWORD g_photoLastOverrideLog = 0;
static BYTE  g_photoSaved[4][8];
struct PhotoPatch { DWORD at; int n; };
static const PhotoPatch kPhotoPatch[4] = { { 0x405A60, 2 }, { 0x405A66, 3 }, { 0x405A78, 3 }, { 0x405A71, 7 } };
static void PhotoPatchApply(bool on)
{
    for (int k = 0; k < 4; ++k) {
        BYTE* p = (BYTE*)kPhotoPatch[k].at; int n = kPhotoPatch[k].n;
        DWORD old; VirtualProtect(p, n, PAGE_EXECUTE_READWRITE, &old);
        if (on) {
            memcpy(g_photoSaved[k], p, n);
            if (k < 3) memset(p, 0x90, n);
            else { p[0] = 0xBE; *(DWORD*)(p + 1) = (DWORD)g_photoRot; p[5] = 0x90; p[6] = 0x90; }
        } else memcpy(p, g_photoSaved[k], n);
        VirtualProtect(p, n, old, &old);
    }
    FlushInstructionCache(GetCurrentProcess(), (void*)0x405A60, 0x20);
}
// v0.87: no crosshair in photo mode. The reticle draw (FUN around 0x4C5CD8) leaves at "je 0x4C6B97" (0x4C5CD2,
// 0F 84 BF 0E 00 00) when there is no weapon; while photo mode is on that becomes "jmp 0x4C6B97" (E9 C0 0E 00 00 90).
static BYTE g_photoRetSaved[6]; static bool g_photoRetOn = false;
static void PhotoReticle(bool hide)
{
    BYTE* p = (BYTE*)0x4C5CD2;
    static const BYTE orig[6] = { 0x0F, 0x84, 0xBF, 0x0E, 0x00, 0x00 };
    __try {
        DWORD old;
        if (hide && !g_photoRetOn) {
            if (memcmp(p, orig, 6) != 0) { Log("photo mode: reticle code not as expected - crosshair stays"); return; }
            VirtualProtect(p, 6, PAGE_EXECUTE_READWRITE, &old);
            memcpy(g_photoRetSaved, p, 6);
            p[0] = 0xE9; *(DWORD*)(p + 1) = 0x4C6B97 - (0x4C5CD2 + 5); p[5] = 0x90;
            VirtualProtect(p, 6, old, &old); g_photoRetOn = true;
        } else if (!hide && g_photoRetOn) {
            VirtualProtect(p, 6, PAGE_EXECUTE_READWRITE, &old);
            memcpy(p, g_photoRetSaved, 6);
            VirtualProtect(p, 6, old, &old); g_photoRetOn = false;
        }
        FlushInstructionCache(GetCurrentProcess(), p, 6);
    } __except (1) { Log("photo mode: reticle patch failed"); }
}
static void PhotoBuildRot()
{
    float cy = cosf(g_photoYaw), sy = sinf(g_photoYaw), cp = cosf(g_photoPitch), sp = sinf(g_photoPitch);
    float f[3] = { cp * sy, sp, cp * cy };
    float r[3] = { cy, 0.0f, -sy };
    float u[3] = { f[1] * r[2] - f[2] * r[1], f[2] * r[0] - f[0] * r[2], f[0] * r[1] - f[1] * r[0] };
    for (int i = 0; i < 3; ++i) { g_photoRot[i] = r[i]; g_photoRot[3 + i] = u[i]; g_photoRot[6 + i] = f[i]; }
}
static void PhotoEnter()
{
    __try {
        if (!*(volatile DWORD*)0x7CF804) return;
        static const BYTE expect[7] = { 0x8D, 0xB4, 0x24, 0xAC, 0x00, 0x00, 0x00 };
        if (memcmp((void*)0x405A71, expect, 7) != 0 || *(BYTE*)0x405A60 != 0x89) { Log("photo mode: camera code not as expected - off"); return; }
        volatile float* pos = (volatile float*)0x67AB6C;
        volatile float* rot = (volatile float*)0x67AB78;
        for (int i = 0; i < 3; ++i) g_photoPos[i] = pos[i];
        for (int i = 0; i < 9; ++i) g_photoRot[i] = rot[i];
        g_photoFov = g_photoFovSaved = *(volatile float*)0x67AD64;
        g_photoFovSaved2 = *(volatile float*)0x61F930;
        if (!(g_photoFov > 5.0f && g_photoFov < 170.0f)) g_photoFov = 60.0f;
        g_photoFovChanged = false; g_photoOverrides = 0;
        g_photoYaw = atan2f(rot[6], rot[8]);
        g_photoPitch = asinf(fmaxf(-1.0f, fminf(1.0f, rot[7])));
        PhotoPatchApply(true);
        PhotoReticle(true);                   // v0.87
        g_photo = true; g_photoFreeze = true; g_photoEnt = *(volatile DWORD*)0x6B70FC; g_photoLoads = g_playerLoads;
        g_phMx = g_phMy = g_phMw = 0; EcHookWindow();       // v1.21: keyboard / mouse camera
        Log("photo mode on (camera %.2f %.2f %.2f, rot f %.2f %.2f %.2f, FOV %.1f / %.1f, %s)", g_photoPos[0], g_photoPos[1], g_photoPos[2],
            rot[6], rot[7], rot[8], g_photoFovSaved, g_photoFovSaved2, InterrogationActiveForPhoto() ? "during an interrogation" : "not interrogating");
    } __except (1) { Log("photo mode: could not start"); }
}
// v0.49.3: photo camera applied AFTER the game's camera update (0x406C90 calls 0x406A50(0x67AB50) for every camera
// mode: follow / shield / scripted). The human-shield camera re-placed itself every frame and beat the early write.
static void PhotoApplyNow()
{
    if (!g_photo) return;
    __try {
        volatile float* pos = (volatile float*)0x67AB6C;
        volatile float* rot = (volatile float*)0x67AB78;
        for (int i = 0; i < 3; ++i) pos[i] = g_photoPos[i];
        for (int i = 0; i < 9; ++i) rot[i] = g_photoRot[i];
        if (g_photoFovChanged) *(volatile float*)0x67AD64 = g_photoFov;
    } __except (1) {}
}
// v1.127: CUSTOM INTERROGATION CAMERAS (user, Nov 29: the prison noose has ONE level camera in every build - a close-up
// on Frank; the author picks a new angle for Uncut / Extended Cut, Retail keeps the game's). The running environment
// interrogation = group record [0x7D112C] (set at 0x4CDF69 from the level's list 0x7E2DC0); record +0 = ordinal,
// name = 0x7DD5D8 + ordinal * 0xE1 (lookup 0x4D1450, count = signed byte 0x7DD5D0). Saved in ExtendedCut_cameras.ini:
// [<group name>] Camera = pos x y z, rows right / up / forward (9), player x y z at the save. While that group runs and
// the player is within 5 m of the saved spot, the camera is written after the game's camera update (like photo mode).
// Photo mode during the interrogation: X (Enter) = save this angle for it, hold Back (Delete) 1 s = remove it.
// [Settings] CustomInterrogationCameras (presets: Retail 0, Uncut 1, Extended Cut 1).
static int g_envCams = 1;
struct EnvCam { char group[64]; float pos[3], rot[9], pl[3]; int mode; bool builtin, off; };   // v1.129: mode = camera mode at the save (-1 = any but follow)
static EnvCam g_envCam[48]; static int g_envCamN = -1;
// v1.130: Extended Cut's own angles, built in (user, Nov 29: only the noose gets one - "it was never shown uncensored").
// The player's own saves in ExtendedCut_cameras.ini win over these (personal, never shipped); "Camera=off" there turns
// a built-in one off (hold Back in photo mode).
static const EnvCam kBuiltinCams[] = {
    // the noose runs as "int analog choke" (Deck 1.130 log); the spot (Frank at the hotspot) tells it apart. User's angle,
    // Deck Nov 29 (1.130 save, camera mode 5).
    { "int analog choke", { 76.7845f, 4.7880f, 35.7869f }, { 0.20226f, 0.00000f, 0.97933f,  -0.11578f, 0.99299f, 0.02391f,  -0.97246f, -0.11822f, 0.20084f },
      { 69.621f, 2.510f, 37.348f }, 5, true, false },
};
static bool EnvCamHasBuiltin(const char* grp)
{
    for (const EnvCam& b : kBuiltinCams) if (!_stricmp(b.group, grp)) return true;
    return false;
}
static void EnvCamPath(char* p) { snprintf(p, MAX_PATH, "%s\\ExtendedCut_cameras.ini", g_dir); }
static void EnvCamLoad()
{
    g_envCamN = 0;
    char path[MAX_PATH]; EnvCamPath(path);
    static char names[8192]; DWORD n = GetPrivateProfileSectionNamesA(names, sizeof(names), path);
    int own = 0;
    for (const char* s = names; n && *s && g_envCamN < 32; s += strlen(s) + 1) {
        char v[512]; GetPrivateProfileStringA(s, "Camera", "", v, sizeof(v), path);
        EnvCam& c = g_envCam[g_envCamN];
        memset(&c, 0, sizeof(c));
        if (!_strnicmp(v, "off", 3)) {          // v1.130: a built-in angle turned off by the player
            strncpy(c.group, s, sizeof(c.group) - 1); c.mode = -1; c.off = true; ++g_envCamN; ++own; continue;
        }
        float* f[15] = { &c.pos[0], &c.pos[1], &c.pos[2], &c.rot[0], &c.rot[1], &c.rot[2], &c.rot[3], &c.rot[4], &c.rot[5],
                         &c.rot[6], &c.rot[7], &c.rot[8], &c.pl[0], &c.pl[1], &c.pl[2] };
        c.mode = -1;
        if (sscanf(v, "%f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %d", f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7], f[8],
                   f[9], f[10], f[11], f[12], f[13], f[14], &c.mode) < 15) continue;
        strncpy(c.group, s, sizeof(c.group) - 1); c.group[sizeof(c.group) - 1] = 0;
        ++g_envCamN; ++own;
    }
    for (const EnvCam& b : kBuiltinCams) if (g_envCamN < 48) g_envCam[g_envCamN++] = b;   // after the player's own: those win
    Log("interrogation cameras: %d own angle(s) in ExtendedCut_cameras.ini + %d built in", own, (int)(sizeof(kBuiltinCams) / sizeof(kBuiltinCams[0])));
}
// v1.128 (Deck 1.127: no "started" line - [0x7D112C] stays 0 during the noose, it is the PROP quick-kill group): an
// interrogation = player [0x6B70FC] +0x1614 = index into the level's group list 0x7E2DC0 (count 0x7E2E14), set at
// 0x4D8961 together with [0x7E2DBC] = that record, -1 when none (0x4D1F90).
static DWORD EnvGroupRec()
{
    __try {
        DWORD p = *(volatile DWORD*)0x6B70FC;
        if (p) {
            int idx = *(volatile int*)(p + 0x1614), n = *(volatile int*)0x7E2E14;
            if (idx >= 0 && idx < n && n <= 64) { DWORD r = *(volatile DWORD*)(0x7E2DC0 + idx * 4); if (r) return r; }
        }
        return *(volatile DWORD*)0x7D112C;
    } __except (1) { return 0; }
}
static const char* EnvGroupName()
{
    __try {
        DWORD g = EnvGroupRec(); if (!g) return nullptr;
        int ord = *(volatile int*)g, cnt = *(volatile signed char*)0x7DD5D0;
        if (ord < 0 || ord >= cnt) return nullptr;
        return (const char*)(0x7DD5D8 + ord * 0xE1);
    } __except (1) { return nullptr; }
}
static bool PlayerPos(float* o)
{
    __try { DWORD p = *(volatile DWORD*)0x6B70FC; if (!p) return false;
        for (int i = 0; i < 3; ++i) o[i] = *(volatile float*)(p + 0x1C + 4 * i); return true; } __except (1) { return false; }
}
static int EnvCamFind(const char* grp)
{
    if (!grp) return -1;
    if (g_envCamN < 0) EnvCamLoad();
    float p[3]; if (!PlayerPos(p)) return -1;
    for (int i = 0; i < g_envCamN; ++i) {
        const EnvCam& c = g_envCam[i];
        if (_stricmp(c.group, grp)) continue;
        if (c.off) return i;                    // v1.130: the player turned this interrogation's built-in angle off
        float dx = p[0] - c.pl[0], dy = p[1] - c.pl[1], dz = p[2] - c.pl[2];
        if (dx * dx + dy * dy + dz * dz < 4.0f) return i;   // v1.131: 2 m (was 5) - the player stands on the hotspot
    }
    return -1;
}
// v1.129 (Deck 1.128: after the interrogation the camera stayed on the custom spot whenever he stood there - player
// +0x1614 keeps the LAST group; it is only reset at level start 0x4D1F90): the angle applies only while the game camera
// is NOT the follow camera. Camera mode = [0x67AB50 + 0x23C] (switch at 0x406AB2: 1 = 3rd person 0x404CD0).
static int CamMode() { __try { return *(volatile int*)0x67AD8C; } __except (1) { return -1; } }
static void EnvCamStore(const char* grp, const float* pos, const float* rot)
{
    float p[3]; if (!grp || !PlayerPos(p)) return;
    char path[MAX_PATH]; EnvCamPath(path);
    char v[512];
    snprintf(v, sizeof(v), "%.4f %.4f %.4f  %.5f %.5f %.5f  %.5f %.5f %.5f  %.5f %.5f %.5f  %.3f %.3f %.3f", pos[0], pos[1], pos[2],
             rot[0], rot[1], rot[2], rot[3], rot[4], rot[5], rot[6], rot[7], rot[8], p[0], p[1], p[2]);
    { int m = CamMode(); if (m >= 0 && m != 1) snprintf(v + strlen(v), sizeof(v) - strlen(v), "  %d", m); }
    WritePrivateProfileStringA(grp, "Camera", v, path);
    EnvCamLoad();
    Log("interrogation cameras: '%s' - new angle saved (camera %.2f %.2f %.2f) - used in Uncut / Extended Cut", grp, pos[0], pos[1], pos[2]);
}
static void EnvCamDelete(const char* grp)
{
    if (!grp) return;
    char path[MAX_PATH]; EnvCamPath(path);
    WritePrivateProfileStringA(grp, nullptr, nullptr, path);
    if (EnvCamHasBuiltin(grp)) WritePrivateProfileStringA(grp, "Camera", "off", path);   // v1.130: keeps the built-in one off too
    EnvCamLoad();
    Log("interrogation cameras: '%s' - custom angle removed (game camera again)", grp);
}
static void EnvCamApply()
{
    static DWORD lastG = 0; static int lastHit = -2;
    DWORD g = EnvGroupRec();
    if (!g) { lastG = 0; lastHit = -2; return; }
    if (!g_envCams || g_photo) return;
    int mode = CamMode();
    int i = EnvCamFind(EnvGroupName());
    // v1.131 (Deck 1.130 video: ~0.4 s of the game's close-up at the start - the game camera is not yet in mode 5 then):
    // the angle holds while the interrogation itself runs ([0x7E2DBC] != 0, cleared when it ends), in any camera mode.
    bool running = false; __try { running = *(volatile DWORD*)0x7E2DBC != 0; } __except (1) {}
    // v1.146 (Deck: noose not finished, victim taken as a HOSTAGE -> the camera stayed on the noose angle): the game keeps
    // [0x7E2DBC] set while the victim is held as a shield (see 0x1399 notes). Holding a hostage more than 1.5 s after the
    // interrogation began = taken hostage out of it -> game camera. (The game briefly flags "hostage" at every start.)
    static DWORD runT = 0; static bool wasRun = false;
    if (running && !wasRun) runT = GetTickCount();
    wasRun = running;
    if (running && g_holdingHostage && GetTickCount() - runT > 1500) running = false;
    if (i >= 0 && (g_envCam[i].off || !running)) i = -1;
    if (i < 0 && lastHit < 0) { lastG = g; return; }   // quiet while nothing to do
    if (g != lastG || i != lastHit) {
        lastG = g; lastHit = i;
        const char* nm = EnvGroupName();
        Log("interrogation cameras: '%s' (camera mode %d) - %s", nm ? nm : "?", mode, i < 0 ? "game camera" : g_envCam[i].builtin ? "built-in angle on" : "your own angle on");
    }
    if (i < 0) return;
    __try {
        volatile float* pos = (volatile float*)0x67AB6C; volatile float* rot = (volatile float*)0x67AB78;
        for (int k = 0; k < 3; ++k) pos[k] = g_envCam[i].pos[k];
        for (int k = 0; k < 9; ++k) rot[k] = g_envCam[i].rot[k];
    } __except (1) {}
}
static void TeleportTick();
static void FakeStickTick();
static void __cdecl Wrap_CameraUpdate(DWORD cam)
{
    FakeStickTick();                      // v0.66 debug (off unless [Developer] FakeStickTest=1)
    TeleportTick();                       // v0.49.6: Load position holds the player on the spot for a few frames
    ((void (__cdecl*)(DWORD))0x406A50)(cam);
    EnvCamApply();                        // v1.127
    PhotoApplyNow();
}
static void PhotoExit()
{
    __try {
        PhotoPatchApply(false);
        PhotoReticle(false);                  // v0.87
        if (g_photoFovChanged) { *(volatile float*)0x67AD64 = g_photoFovSaved; *(volatile float*)0x61F930 = g_photoFovSaved2; }
        volatile float* rot = (volatile float*)0x67AB78;
        Log("CAMERA AT EXIT: pos %.3f %.3f %.3f | right %.4f %.4f %.4f | up %.4f %.4f %.4f | forward %.4f %.4f %.4f | FOV %.1f",
            g_photoPos[0], g_photoPos[1], g_photoPos[2], rot[0], rot[1], rot[2], rot[3], rot[4], rot[5], rot[6], rot[7], rot[8], g_photoFov);
        *(volatile float*)0x6769FC = 1.0f;
        *(volatile BYTE*)0x736738 = 0;
    } __except (1) {}
    PhotoHoldClocks(false); g_photoStepFrames = 0;          // v1.64
    g_photo = false;
    for (int i = 0; i < P_COUNT; ++i) if (g_raw[i]) g_padIgnore[i] = true;
    Log("photo mode off");
}
// v0.76 DEV (stump viewer, [Developer] PhotoRemote=1): while photo mode is on, the camera can be set from
// <plugin folder>\photo_cam.txt = "x y z yaw pitch" (radians, the photo camera's own yaw / pitch). Read when the
// file changes; "Done n" is written to photo_cam_done.txt so a script knows the camera moved. Pad input still works.
static int g_devPhotoRemote = 0;
// v0.76 DEV ([Developer] AlwaysGib=1): shooting a CORPSE always passes the 10 / 20 % gib roll (0x410F00, called only
// at 0x412C4E) -> its limb comes off once the hits use up the limb's health (head / arms 15, legs 30). For the stump
// viewer on the laptop. Off = the game's roll.
static int g_devAlwaysGib = 0;
static char __cdecl Hook_GibRoll(int dmgType, int flags)
{
    if (g_devAlwaysGib) return 1;
    return ((char (__cdecl*)(int, int))0x410F00)(dmgType, flags);
}
static void PhotoRemote()
{
    if (!g_devPhotoRemote) return;
    static FILETIME last = {};
    static int n = 0;
    char p[MAX_PATH]; snprintf(p, MAX_PATH, "%s\\photo_cam.txt", g_dir);
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(p, GetFileExInfoStandard, &a)) return;
    if (CompareFileTime(&a.ftLastWriteTime, &last) == 0) return;
    last = a.ftLastWriteTime;
    FILE* f = fopen(p, "r"); if (!f) return;
    float x, y, z, yaw, pitch;
    int k = fscanf(f, "%f %f %f %f %f", &x, &y, &z, &yaw, &pitch);
    fclose(f);
    if (k != 5) return;
    g_photoPos[0] = x; g_photoPos[1] = y; g_photoPos[2] = z; g_photoYaw = yaw; g_photoPitch = pitch;
    PhotoBuildRot();
    ++n;
    char q[MAX_PATH]; snprintf(q, MAX_PATH, "%s\\photo_cam_done.txt", g_dir);
    if (FILE* g = fopen(q, "w")) { fprintf(g, "Done %d\n", n); fclose(g); }
    Log("photo remote #%d: camera %.3f %.3f %.3f yaw %.3f pitch %.3f", n, x, y, z, yaw, pitch);
}
static void PhotoFrame()
{
    static bool comboWas = false, yWas = false;
    static DWORD last = GetTickCount();
    DWORD now = GetTickCount(); float dt = (now - last) / 1000.0f; last = now;
    if (dt > 0.1f) dt = 0.1f;
    bool combo = g_raw[P_L3] && g_raw[P_R3];
    // v1.19: pause screen + Extended menu allowed in photo mode (Start passes through). While the game is paused the
    // photo camera takes no input, the game runs at normal speed (the pause stops it) and the HUD flag is lifted; a
    // level restart / quit (new player entity or no level) ends photo mode. Buttons held when unpausing are ignored.
    static bool wasPaused = false, bBlock = false;
    bool paused = PhotoHeld();                               // v1.29: + game menus + 0.6 s after
    if (g_photo) {
        DWORD ent = 0; BYTE lvl = 0;
        __try { ent = *(volatile DWORD*)0x6B70FC; lvl = *(volatile BYTE*)0x759BDC; } __except (1) {}
        if (ent != g_photoEnt || !(lvl & 1) || g_playerLoads != g_photoLoads) {      // v1.165: + checkpoint restart
            Log("photo mode: the level restarted / ended"); PhotoExit(); comboWas = combo; wasPaused = false; return; }
    }
    if (paused) {
        if (g_photo && !wasPaused) { __try { *(volatile float*)0x6769FC = 1.0f; } __except (1) {} PhotoHoldClocks(false); Log("photo mode: game paused (camera input off until you resume)"); }
        wasPaused = true; comboWas = combo; yWas = g_raw[P_NORTH]; return;
    }
    if (wasPaused) { wasPaused = false; bBlock = g_raw[P_EAST]; yWas = g_raw[P_NORTH]; comboWas = combo; }
    if (bBlock && !g_raw[P_EAST]) bBlock = false;
    if (combo && !comboWas && !g_enhOpen) { if (g_photo) PhotoExit(); else PhotoEnter(); }
    comboWas = combo;
    static bool kWas = true, fWas = true, eWas = true, bsWas = true;   // v1.21 keyboard (true = wait for a release first)
    bool kKey = PhotoKey(g_photoKeyVk), kF = PhotoKey('F'), kEnter = PhotoKey(VK_RETURN), kBs = PhotoKey(VK_BACK);
    bool kToggle = kKey && !kWas, kFreeze = kF && !fWas, kSave = kEnter && !eWas, kLeave = kBs && !bsWas;
    kWas = kKey; fWas = kF; eWas = kEnter; bsWas = kBs;
    if (kToggle && !g_enhOpen && (g_photo || (*(volatile BYTE*)0x759BDC & 1))) {
        if (g_photo) { PhotoExit(); return; }
        PhotoEnter(); if (g_photo) Log("photo mode: started from the keyboard (W A S D / E Q / mouse, %s or Backspace leaves)", "the key");
    }
    if (!g_photo) return;
    if ((g_raw[P_EAST] && !combo && !bBlock) || kLeave) { PhotoExit(); return; }
    if ((g_raw[P_NORTH] && !yWas) || kFreeze) g_photoFreeze = !g_photoFreeze;
    yWas = g_raw[P_NORTH];
    {   // v1.64: frame step (true freeze only): tap = one frame, hold = keep going
        static bool stWas = false; static DWORD stDown = 0;
        bool st = g_raw[P_DRIGHT] || PhotoKey(VK_OEM_PERIOD);
        if (g_photoFreeze && g_photoTrueFreeze) {
            if (st && !stWas) { g_photoStepFrames = 1; stDown = now; }
            else if (st && now - stDown > 400) g_photoStepFrames = 1;
        }
        stWas = st;
        g_photoStepHeld = st && g_photoFreeze && g_photoTrueFreeze;   // v1.149: sounds run while it is held
    }
    // v0.49: is something else moving the camera (e.g. an interrogation camera)? compare with what we wrote
    __try {
        volatile float* cp = (volatile float*)0x67AB6C;
        float dd = fabsf(cp[0] - g_photoPos[0]) + fabsf(cp[1] - g_photoPos[1]) + fabsf(cp[2] - g_photoPos[2]);
        if (dd > 0.01f) {
            ++g_photoOverrides;
            if (GetTickCount() - g_photoLastOverrideLog > 2000) {
                g_photoLastOverrideLog = GetTickCount();
                Log("camera tool: the game moved the camera (%d times) - now %.2f %.2f %.2f", g_photoOverrides, cp[0], cp[1], cp[2]);
            }
        }
    } __except (1) {}
    // v0.49: X = save this camera to the log; D-pad up / down = zoom (narrower / wider lens)
    static bool xWas = false;
    if ((g_raw[P_WEST] && !xWas) || kSave) {
        __try {
            volatile float* rot = (volatile float*)0x67AB78;
            DWORD pl = *(volatile DWORD*)0x7CF804;
            float px = 0, py = 0, pz = 0;
            if (pl) { px = *(volatile float*)(pl + 0x1C); py = *(volatile float*)(pl + 0x20); pz = *(volatile float*)(pl + 0x24); }
            ++g_photoSaves;
            LogPairPlacement("camera saved");
            { float cam[3] = { g_photoPos[0], g_photoPos[1], g_photoPos[2] }, fw[3] = { rot[6], rot[7], rot[8] }; LogQkPlacement(cam, fw); }
            Log("CAMERA SAVED #%d: pos %.3f %.3f %.3f | right %.4f %.4f %.4f | up %.4f %.4f %.4f | forward %.4f %.4f %.4f | FOV %.1f | player %.3f %.3f %.3f",
                g_photoSaves, g_photoPos[0], g_photoPos[1], g_photoPos[2], rot[0], rot[1], rot[2], rot[3], rot[4], rot[5],
                rot[6], rot[7], rot[8], g_photoFov, px, py, pz);
            if (const char* grp = EnvGroupName()) EnvCamStore(grp, g_photoPos, g_photoRot);   // v1.127
            else Log("interrogation cameras: no interrogation running - angle only logged");
            g_padIgnore[P_WEST] = false;
        } __except (1) { Log("camera tool: save failed"); }
        if (g_pad) SDL_RumbleGamepad(g_pad, 0x6000, 0x6000, 120);   // a short buzz = saved
    }
    xWas = g_raw[P_WEST];
    {   // v1.127: hold Back (or Delete) 1 s during an interrogation = remove its custom angle
        static DWORD backDown = 0; static bool done = false;
        bool b = g_raw[P_BACK] || PhotoKey(VK_DELETE);
        if (!b) { backDown = 0; done = false; }
        else if (!backDown) backDown = now;
        else if (!done && now - backDown > 1000) {
            done = true;
            const char* grp = EnvGroupName();
            int k = grp ? EnvCamFind(grp) : -1;
            if (k >= 0 && !g_envCam[k].off) { EnvCamDelete(grp); if (g_pad) SDL_RumbleGamepad(g_pad, 0xA000, 0xA000, 400); }
        }
    }
    float zoom =(g_raw[P_DUP] || PhotoKey(VK_PRIOR) ? -1.0f : 0.0f) + (g_raw[P_DDOWN] || PhotoKey(VK_NEXT) ? 1.0f : 0.0f);
    int wheel = g_phMw; g_phMw = 0;                         // v1.21: mouse wheel up = closer (narrower lens)
    if (zoom != 0.0f || wheel) {
        g_photoFov += zoom * 20.0f * dt - wheel / 120.0f * 3.0f;
        if (g_photoFov < 10.0f) g_photoFov = 10.0f;
        if (g_photoFov > 90.0f) g_photoFov = 90.0f;
        g_photoFovChanged = true;
    }
    if (g_photoFovChanged) {
        __try {
            float was = *(volatile float*)0x67AD64;
            *(volatile float*)0x67AD64 = g_photoFov;
            static DWORD lastFovLog = 0;
            if (fabsf(was - g_photoFov) > 0.5f && GetTickCount() - lastFovLog > 2000) {
                lastFovLog = GetTickCount(); Log("camera tool: the game reset the zoom to %.1f (we set %.1f)", was, g_photoFov);
            }
        } __except (1) {}
    }
    auto dz = [](float v) { return fabsf(v) < 0.15f ? 0.0f : (v - (v > 0 ? 0.15f : -0.15f)) / 0.85f; };
    float lx = dz(Axis(SDL_GAMEPAD_AXIS_LEFTX)), ly = dz(Axis(SDL_GAMEPAD_AXIS_LEFTY));
    float rx = dz(Axis(SDL_GAMEPAD_AXIS_RIGHTX)), ry = dz(Axis(SDL_GAMEPAD_AXIS_RIGHTY));
    float lt = Axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER), rt = Axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    // v1.21 keyboard + mouse: W A S D / E Q move, arrows + mouse look, Shift fast, Ctrl slow
    lx += (PhotoKey('D') ? 1.0f : 0.0f) - (PhotoKey('A') ? 1.0f : 0.0f);
    ly += (PhotoKey('S') ? 1.0f : 0.0f) - (PhotoKey('W') ? 1.0f : 0.0f);
    rt += PhotoKey('E') ? 1.0f : 0.0f; lt += PhotoKey('Q') ? 1.0f : 0.0f;
    rx += (PhotoKey(VK_RIGHT) ? 1.0f : 0.0f) - (PhotoKey(VK_LEFT) ? 1.0f : 0.0f);
    ry += (PhotoKey(VK_DOWN) ? 1.0f : 0.0f) - (PhotoKey(VK_UP) ? 1.0f : 0.0f);
    bool slow = g_raw[P_LB] || PhotoKey(VK_CONTROL), fast = g_raw[P_RB] || PhotoKey(VK_SHIFT);
    float speed = g_photoMoveSpeed * (slow ? 0.25f : 1.0f) * (fast ? 4.0f : 1.0f);
    float turn = g_photoTurnSpeed * (slow ? 0.35f : 1.0f);
    g_photoYaw += rx * 1.2f * turn * dt;
    g_photoPitch += (g_photoInvertY ? -ry : ry) * 0.9f * turn * dt;      // v0.49.1: stick up = look up (v0.49.2: option)
    { int mx = g_phMx, my = g_phMy; g_phMx = g_phMy = 0;               // v1.21: mouse look
      g_photoYaw += mx * 0.0025f * turn; g_photoPitch += (g_photoInvertY ? -my : my) * 0.0025f * turn; }
    if (g_photoPitch > 1.5f) g_photoPitch = 1.5f;
    if (g_photoPitch < -1.5f) g_photoPitch = -1.5f;
    PhotoBuildRot();
    const float* r = g_photoRot; const float* f = g_photoRot + 6;
    for (int i = 0; i < 3; ++i) g_photoPos[i] += (r[i] * lx - f[i] * ly) * speed * dt;
    g_photoPos[1] += (rt - lt) * speed * dt;
    // v1.165 (user: frame stepping a quick kill shows no wounds / face blood until photo mode is left): the game clock
    // [0x676BCC] stayed held during a step, and the kill's blood timer + our timed wound marks run on it. A step now
    // lets the clocks run for that one world update, so they keep pace with the animation.
    PhotoHoldClocks(g_photoFreeze && g_photoTrueFreeze && g_photoStepFrames == 0);  // v1.64
    PhotoRemote();                                       // v0.76 dev: camera from photo_cam.txt (stump viewer)
    __try {
        volatile float* pos = (volatile float*)0x67AB6C;
        for (int i = 0; i < 3; ++i) pos[i] = g_photoPos[i];
        volatile float* rot = (volatile float*)0x67AB78;      // v0.49.1: interrogation cameras skip the copy
        for (int i = 0; i < 9; ++i) rot[i] = g_photoRot[i];
        *(volatile float*)0x6769FC = g_photoFreeze && !g_photoTrueFreeze ? 1000.0f : 1.0f;   // v1.64: true freeze = normal time, world update skipped
        *(volatile BYTE*)0x736738 = 1;
    } __except (1) {}
}

// ---------------------------------------------------------------- hook helpers
static bool PatchPointer(void** slot, void* value, void** original)
{
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) return false;
    if (original) *original = *slot;
    *slot = value;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

// replace an import of pun.exe (by dll + function name)
static bool PatchImport(const char* dll, const char* func, void* hook, void** original)
{
    BYTE* base = (BYTE*)GetModuleHandleA(nullptr);
    auto dos = (IMAGE_DOS_HEADER*)base;
    auto nt  = (IMAGE_NT_HEADERS*)(base + dos->e_lfanew);
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (auto imp = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); imp->Name; ++imp) {
        if (_stricmp((char*)(base + imp->Name), dll)) continue;
        auto names = (IMAGE_THUNK_DATA*)(base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        auto slots = (IMAGE_THUNK_DATA*)(base + imp->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots) {
            if (names->u1.Ordinal & IMAGE_ORDINAL_FLAG) continue;
            auto ibn = (IMAGE_IMPORT_BY_NAME*)(base + names->u1.AddressOfData);
            if (!strcmp((char*)ibn->Name, func))
                return PatchPointer((void**)&slots->u1.Function, hook, original);
        }
    }
    return false;
}

// ---------------------------------------------------------------- v1.40: game tables per preset
// The three presets (Gore tab) also pick the game's tables at the next start: Extended Cut = the installed
// tables.vpp, Original (Retail) = dvd_pc\data\tables_retail.vpp, Uncut = tables_uncut.vpp (made by the installer from
// the player's files). pun.exe opens its packfiles with CreateFileA - the open of "tables.vpp" is pointed at the chosen
// file. A missing file = the normal tables.vpp (logged). [Gore] Tables 0 Retail, 1 Uncut, 2 Extended Cut.
static int  g_tablesSel = 2, g_tablesLoaded = 2;
static char g_tablesAlt[MAX_PATH];
static const char* kTablesNames[3] = { "Original (Retail)", "Uncut", "Extended Cut" };
static const char* kTablesFiles[3] = { "tables_retail.vpp", "tables_uncut.vpp", "tables.vpp" };
typedef HANDLE (WINAPI* CreateFileA_t)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
static CreateFileA_t o_CreateFileA = nullptr;
static HANDLE WINAPI Hook_CreateFileA(LPCSTR n, DWORD a, DWORD sh, LPSECURITY_ATTRIBUTES sa, DWORD cd, DWORD f, HANDLE t)
{
    if (g_tablesAlt[0] && n) {
        size_t l = strlen(n);
        if (l >= 10 && !_stricmp(n + l - 10, "tables.vpp") && (l == 10 || n[l - 11] == '\\' || n[l - 11] == '/')) {
            static int logged = 0;
            if (logged++ < 3) Log("tables: %s -> %s", n, g_tablesAlt);
            n = g_tablesAlt;
        }
    }
    return o_CreateFileA(n, a, sh, sa, cd, f, t);
}
static bool TablesFileThere(int sel)
{
    if (sel == 2) return true;
    char exe[MAX_PATH], q[MAX_PATH]; GetModuleFileNameA(NULL, exe, MAX_PATH); if (char* z = strrchr(exe, '\\')) *z = 0;
    snprintf(q, MAX_PATH, "%s\\dvd_pc\\data\\%s", exe, kTablesFiles[sel]);
    return GetFileAttributesA(q) != INVALID_FILE_ATTRIBUTES;
}
static void InstallTablesSwitch(const char* ini)
{
    g_tablesSel = (int)GetPrivateProfileIntA("Gore", "Tables", 2, ini);
    if (g_tablesSel < 0 || g_tablesSel > 2) g_tablesSel = 2;
    g_tablesLoaded = 2;
    if (g_tablesSel != 2) {
        char exe[MAX_PATH]; GetModuleFileNameA(NULL, exe, MAX_PATH); if (char* z = strrchr(exe, '\\')) *z = 0;
        snprintf(g_tablesAlt, MAX_PATH, "%s\\dvd_pc\\data\\%s", exe, kTablesFiles[g_tablesSel]);
        if (GetFileAttributesA(g_tablesAlt) == INVALID_FILE_ATTRIBUTES) {
            Log("tables: %s chosen, but %s is not installed - the normal tables.vpp is used", kTablesNames[g_tablesSel], kTablesFiles[g_tablesSel]);
            g_tablesAlt[0] = 0;
        } else if (PatchImport("KERNEL32.dll", "CreateFileA", (void*)Hook_CreateFileA, (void**)&o_CreateFileA)) {
            g_tablesLoaded = g_tablesSel;
        } else { Log("tables: CreateFileA import not found - the normal tables.vpp is used"); g_tablesAlt[0] = 0; }
    }
    Log("tables: %s (%s)", kTablesNames[g_tablesLoaded], kTablesFiles[g_tablesLoaded]);
}

// ---------------------------------------------------------------- menus: the console pad query
// 0x55CF90 is the console version's "pad direction pressed?" function, gutted on PC to "return 0"
// (xor eax,eax / ret). The menu code still calls it next to every arrow-key check:
//   id 0 = up, 1 = down, 2 = left, 3 = right.   cdecl (player, unknown, id) -> int
// We put it back: it answers from the D-pad / left stick, with key-style auto repeat.
// Only menus call it, so "called in the last 250 ms" also tells us a menu is open.
static DWORD g_lastMenuQuery = 0;
static DWORD g_lastPopup = 0;        // v0.12: last time the pop-up box input handler 0x4768E0 ran
static bool  g_menuActive = false;
static bool  g_menuActiveFwd() { return g_menuActive; }   // v1.29 (used by PhotoHeld above)
static bool  g_dirDown[4], g_dirFire[4];
static bool  g_dirPulse[4];   // v0.50.8: one-update press for the Extended menu (it reads every frame itself)
static DWORD g_dirNext[4];
static bool  g_dirStick[4], g_dirRead[4];   // v0.50.7
static DWORD g_dirSet[4];
static int   g_unknownIdLogs = 0;

static void UpdateMenuDirections()
{
    float lx = Axis(SDL_GAMEPAD_AXIS_LEFTX), ly = Axis(SDL_GAMEPAD_AXIS_LEFTY);
    // v0.50.7: stick with hysteresis (on at 0.5, off below 0.35) - near half tilt it used to flicker on / off
    float th[4];
    for (int i = 0; i < 4; ++i) th[i] = g_dirStick[i] ? 0.35f : 0.5f;
    g_dirStick[0] = ly < -th[0]; g_dirStick[1] = ly > th[1]; g_dirStick[2] = lx < -th[2]; g_dirStick[3] = lx > th[3];
    bool now[4] = {
        g_raw[P_DUP]    || g_dirStick[0],   // v0.20: raw buttons (the enhancements menu masks g_down)
        g_raw[P_DDOWN]  || g_dirStick[1],
        g_raw[P_DLEFT]  || g_dirStick[2],
        g_raw[P_DRIGHT] || g_dirStick[3] };
    DWORD t = GetTickCount();
    for (int i = 0; i < 4; ++i) {
        // v0.50.7: a press stays up until the menu has read it once (or 300 ms passed). Before, it lasted exactly one
        // plugin update - if the menu did not ask during that update the press was lost (D-pad / stick felt dead).
        if (g_dirFire[i] && (g_dirRead[i] || (LONG)(t - g_dirSet[i]) > 300)) g_dirFire[i] = false;
        bool fire = false;
        if (now[i] && !g_dirDown[i]) { fire = true; g_dirNext[i] = t + 400; }      // first press
        else if (now[i] && (LONG)(t - g_dirNext[i]) >= 0) { fire = true; g_dirNext[i] = t + 120; } // repeat
        g_dirPulse[i] = fire;
        if (fire) { g_dirFire[i] = true; g_dirRead[i] = false; g_dirSet[i] = t; }
        g_dirDown[i] = now[i];
    }
    // The pad query is also called during gameplay, so "recently called" alone is not enough:
    // a menu counts as open only while the game is paused (byte 0x736109) or not in a level
    // (bit 0 of 0x759BDC is set while a level is running).
    bool paused  = *(volatile BYTE*)0x736109 != 0;
    bool inLevel = (*(volatile BYTE*)0x759BDC & 1) != 0;
    bool popup = (t - g_lastPopup) < 250;      // v0.12: a pop-up box (OK / CANCEL / Continue) is open
    bool active = ((t - g_lastMenuQuery) < 250 && (paused || !inLevel)) || popup;
    if (active != g_menuActive) { g_menuActive = active; Log("menu %s", active ? "opened" : "closed"); }
}

static int __cdecl Hook_PadQuery(int player, int unk, int id)
{
    g_lastMenuQuery = GetTickCount();
    if (g_enhOpen) return 0;                   // v0.20: the enhancements menu has the pad
    if (id >= 0 && id < 4) {   // v0.50.7: a press counts in the first frame the menu reads it (never twice)
        static DWORD readFrame[4];
        if (!g_dirFire[id]) return 0;
        if (!g_dirRead[id]) { g_dirRead[id] = true; readFrame[id] = g_frameNo; return 1; }
        return readFrame[id] == g_frameNo ? 1 : 0;
    }
    // (one menu passes a pointer here, e.g. 22080776 - not a direction; answered 0 as before)
    if (g_unknownIdLogs < 3) { ++g_unknownIdLogs; Log("menu pad query with unknown id %d (ignored)", id); }
    return 0;
}

// v0.77: PROFILES screen - switching between the New / Delete column and the profile names (menu object 0x74F4B0,
// callback 0x488B10) only checks the KEYBOARD arrows / numpad 4 6 (0x534800 with DIK 0xCD, 0x4D, 0xCB, 0x4B; any one
// toggles the column). The pad never reached it (user, Steam Controller). The first check (0x488B79, DIK right) also
// answers yes when the pad's left or right fired (D-pad or stick), once per press like Hook_PadQuery.
static void PatchCall(DWORD site, void* hook, DWORD expectedTarget);
typedef char (__cdecl* KeyHit_t)(int, int);
static char __cdecl Hook_ProfileColumn(int dik, int flag)
{
    char r = ((KeyHit_t)0x534800)(dik, flag);
    if (r || g_enhOpen) return r;
    for (int i = 2; i <= 3; ++i)
        if (g_dirFire[i] && !g_dirRead[i]) { g_dirRead[i] = true; return 1; }
    return 0;
}
static void InstallMenuHook()
{
    PatchCall(0x488B79, (void*)Hook_ProfileColumn, 0x534800);   // v0.77 profiles screen: pad left / right
    BYTE* p = (BYTE*)0x55CF90;
    if (!(p[0] == 0x33 && p[1] == 0xC0 && p[2] == 0xC3)) { Log("menu hook: 0x55CF90 not the expected stub - skipped"); return; }
    DWORD old; VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old);
    p[0] = 0xE9; *(LONG*)(p + 1) = (LONG)((DWORD)Hook_PadQuery - (0x55CF90 + 5));
    VirtualProtect(p, 5, old, &old);
    Log("menu hook installed (console pad query restored)");
}

// ---------------------------------------------------------------- analog sticks: the console stick reader
// 0x53D880 is the console's "read analog stick" function, gutted on PC to write 0, 0:
//   cdecl (player, stick 0 = left / 1 = right, float* x, float* y, int unknown)
// Player movement, interrogations and other systems still call it. We put it back.
static int g_stickCallerLogs = 0;
static DWORD g_stickCallers[32];

// v0.66 debug (tester: "no full 360 with the stick when walking or crouching"): [Developer] FakeStickTest=1 feeds the
// left stick by itself once a level runs - 8 steps of 3 s: angles 0 / 30 / 60 / 90 deg at tilt 1.0 and 0.4 - and logs
// the player's position at the start and end of each step. Not in the menu. 0 = off.
static int g_fakeStickTest = 0;
static float g_fakeX = 0, g_fakeY = 0;
static bool g_fakeOn = false;
static float g_tpPos[3], g_tpRot[9];   // teleport (v0.49.6; moved up for the v0.66 stick test)
static int   g_tpFrames = 0;
static bool  g_tpDirty = false;   // v1.99b: the fetch key used g_tpPos - Load position reads the saved spot again
static void FakeStickTick()
{
    static DWORD t0 = 0; static int lastStep = -2; static float sp[3], home[3], homeRot[9]; static bool haveHome = false;
    if (!g_fakeStickTest) return;
    DWORD e = 0; __try { e = *(volatile DWORD*)0x6B70FC; } __except (1) { e = 0; }
    if (!e) { t0 = 0; g_fakeOn = false; return; }
    const int D = (g_fakeStickTest > 1 ? g_fakeStickTest : 8) * 1000;
    if (!t0) { t0 = GetTickCount(); lastStep = -2; haveHome = false; Log("fakestick: level running - test starts in %d s", D / 1000); }
    int step = (int)(GetTickCount() - t0 - D) / 1500;   // 0.5 s back home + 1 s stick per step
    if ((int)(GetTickCount() - t0) < D) step = -1;
    static const float ang[4] = { 0, 20, 40, 60 }, mag[2] = { 1.0f, 0.4f };
    float p[3] = {0};
    __try { memcpy(p, (void*)(e + 0x1C), 12); } __except (1) {}
    if (step != lastStep) {
        if (lastStep >= 0 && lastStep < 8) {
            float dx = p[0] - sp[0], dz = p[2] - sp[2];
            float a = atan2f(dx, dz) * 57.2958f, d = sqrtf(dx * dx + dz * dz);
            Log("fakestick step %d: stick %.0f deg tilt %.1f -> moved %.2f m, world angle %.1f deg (dy %.2f)", lastStep,
                ang[lastStep % 4], mag[lastStep / 4], d, a, p[1] - sp[1]);
        }
        if (step == 0 && !haveHome) { memcpy(home, p, 12); __try { memcpy(homeRot, (void*)(e + 0x28), 36); } __except (1) {} haveHome = true; }
        if (step >= 0 && step < 8 && haveHome) {   // back to the same spot (teleport holds it a few frames)
            memcpy(g_tpPos, home, 12); memcpy(g_tpRot, homeRot, 36); g_tpFrames = 10;
        }
        lastStep = step;
    }
    bool settling = ((GetTickCount() - t0 - D) % 1500) < 500;
    if (step >= 0 && step < 8 && settling) { g_fakeOn = false; memcpy(sp, p, 12); return; }
    if (step >= 0 && step < 8) {
        float a = ang[step % 4] / 57.2958f, m = mag[step / 4];
        g_fakeX = sinf(a) * m; g_fakeY = -cosf(a) * m; g_fakeOn = true;
    } else g_fakeOn = false;
}
static void StickValue(int stick, float* ox, float* oy)
{
    if (stick == 0 && g_fakeOn) { *ox = g_fakeX; *oy = g_fakeY; return; }
    float x = Axis(stick ? SDL_GAMEPAD_AXIS_RIGHTX : SDL_GAMEPAD_AXIS_LEFTX);
    float y = Axis(stick ? SDL_GAMEPAD_AXIS_RIGHTY : SDL_GAMEPAD_AXIS_LEFTY);
    float mag = sqrtf(x * x + y * y);
    if (mag <= g_cfg.nativeDeadzone) { *ox = 0; *oy = 0; return; }
    float m = (fminf(mag, 1.0f) - g_cfg.nativeDeadzone) / (1.0f - g_cfg.nativeDeadzone);
    x = x / mag * m; y = y / mag * m;
    if (g_cfg.invertNativeY) y = -y;       // SDL's direction is what the game expects (tested on Deck)
    *ox = x; *oy = y;
}

static void __cdecl Hook_ReadStick(int player, int stick, float* x, float* y, int unk)
{
    if (x) *x = 0; if (y) *y = 0;
    DWORD caller = (DWORD)_ReturnAddress();
    if (caller == 0x464A23 || caller == 0x464A39) g_lastChoiceRead = GetTickCount();
    bool known = false;
    for (int i = 0; i < g_stickCallerLogs; ++i) if (g_stickCallers[i] == caller) { known = true; break; }
    if (!known && g_stickCallerLogs < 32) { g_stickCallers[g_stickCallerLogs++] = caller; Log("stick reader used by %08X (stick %d)", caller, stick); }
    if (x && y && stick == 0 && g_fakeOn) { StickValue(0, x, y); return; }   // v0.66 debug
    if (x && y && stick == 0 && g_walkOn && !g_enhOpen && !g_photo) { *x = g_walkX; *y = g_walkY; return; }   // v1.150 walk key
    if (!x || !y || !g_pad || g_enhOpen || g_photo) return;
    if (stick == 0 && g_cfg.nativeLeftStick)  StickValue(0, x, y);
    bool interrogating = *(volatile DWORD*)0x7E2DBC != 0;
    if (stick == 1 && (g_cfg.nativeRightStick || (interrogating && g_cfg.interrogationNativeStick))) StickValue(1, x, y);
}

static int PatchCallsTo(DWORD lo, DWORD hi, DWORD target, void* hook, const char* what);
// v0.66: ThirteenAG's Fusion Fix adds its own Options entry in row 4 (only when the list has 3 rows) and takes over
// that row's input - our "Extended Menu" entry would open its menu. With the Fusion Fix present we leave the row to it.
static bool FusionFixPresent()
{
    if (GetModuleHandleA("ThePunisher.FusionFix.asi")) return true;
    char exe[MAX_PATH]; GetModuleFileNameA(NULL, exe, MAX_PATH); if (char* q = strrchr(exe, '\\')) *q = 0;
    const char* dirs[] = { "", "\\scripts", "\\plugins" };
    for (const char* d : dirs) {
        char f[MAX_PATH]; snprintf(f, MAX_PATH, "%s%s\\ThePunisher.FusionFix.asi", exe, d);
        if (GetFileAttributesA(f) != INVALID_FILE_ATTRIBUTES) return true;
    }
    char pat[MAX_PATH]; snprintf(pat, MAX_PATH, "%s\\scripts\\*", exe);
    WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA(pat, &fd);
    bool found = false;
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == '.') continue;
            char f[MAX_PATH]; snprintf(f, MAX_PATH, "%s\\scripts\\%s\\ThePunisher.FusionFix.asi", exe, fd.cFileName);
            if (GetFileAttributesA(f) != INVALID_FILE_ATTRIBUTES) { found = true; break; }
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    return found;
}
static void InstallStickHook()
{
    // v0.66: the 12 CALLS to 0x53D880 are redirected (was: a jmp written over the function's first bytes). Same
    // result for the game, but the function's own bytes stay as they are - ThirteenAG's Fusion Fix finds its menu
    // code with a byte pattern that runs into 0x53D880 (notes\FUSIONFIX_REVIEW.md). No jmp / pointer to it exists.
    BYTE* p = (BYTE*)0x53D880;
    if (!(p[0] == 0x8B && p[1] == 0x44 && p[2] == 0x24 && p[3] == 0x0C)) { Log("stick hook: 0x53D880 not as expected - skipped"); return; }
    int n = PatchCallsTo(0x401000, 0x5EB000, 0x53D880, (void*)Hook_ReadStick, "console stick reader");
    Log("stick hook installed (console stick reader restored, %d calls)", n);
}

// ---------------------------------------------------------------- keyboard injection
// The game does not read the keyboard with GetKeyboardState for gameplay - its window procedure
// passes every WM_KEYDOWN/WM_KEYUP to an internal key-event function (0x534930) that keeps its own
// key tables indexed by DirectInput scan code. We call that same function on button press/release,
// so the game sees exactly what a real key press would give it.
//   0x534930: eax = scan code, [esp+4] = 1 down / 0 up, [esp+8] = event age in ms (0 = now), caller cleans stack
static const DWORD kGameKeyEvent = 0x534930;
static const DWORD kInputReady   = 0xcc3194;   // byte: game's input system initialised
static const DWORD kCurrentInterrogation = 0x7e2dbc; // pointer to the running interrogation, 0 if none
                                                     // (0x7d112c was wrong: it stays set after melee-item kills)

static int VkToScan(int vk)
{
    switch (vk) {   // extended keys: DirectInput code = scan code + 0x80
    case VK_UP: return 0xC8; case VK_DOWN: return 0xD0; case VK_LEFT: return 0xCB; case VK_RIGHT: return 0xCD;
    case VK_INSERT: return 0xD2; case VK_DELETE: return 0xD3; case VK_HOME: return 0xC7; case VK_END: return 0xCF;
    case VK_PAUSE: return 0x45;   // the game checks 0x45 for its pause key (Pause sends scan 0x45, not extended)
    case VK_PRIOR: return 0xC9; case VK_NEXT: return 0xD1; case VK_RCONTROL: return 0x9D; case VK_RMENU: return 0xB8;
    case VK_SHIFT: case VK_LSHIFT: return 0x2A; case VK_RSHIFT: return 0x36;
    case VK_CONTROL: case VK_LCONTROL: return 0x1D; case VK_MENU: case VK_LMENU: return 0x38;
    }
    return (int)MapVirtualKeyA((UINT)vk, 0 /*MAPVK_VK_TO_VSC*/) & 0xFF;
}

static void GameKeyEvent(int scan, int down)
{
    if (!*(volatile BYTE*)kInputReady || scan <= 0) return;
    DWORD fn = kGameKeyEvent;
    __asm {
        push 0
        push down
        mov  eax, scan
        call fn
        add  esp, 8
    }
}

static void MessageKeyEvent(int vk, int scan, int down)
{
    HWND w = GetActiveWindow();               // the game's window (we run on the game's thread)
    if (!w) w = GetForegroundWindow();
    if (!w) { GameKeyEvent(scan, down); return; }
    LPARAM lp = 1 | ((LPARAM)(scan & 0x7F) << 16);
    if (scan & 0x80) lp |= (LPARAM)1 << 24;   // extended key
    if (!down) lp |= ((LPARAM)1 << 30) | ((LPARAM)1 << 31);
    PostMessageA(w, down ? WM_KEYDOWN : WM_KEYUP, (WPARAM)vk, lp);
}

static int g_keyLogCount = 0;
static int  g_keySentVk[P_COUNT];   // key currently held down for each pad input (0 = none)

static void SendKeyNow(int i, int vk, int down)
{
    int scan = VkToScan(vk);
    if (g_cfg.keyMethod == 1) MessageKeyEvent(vk, scan, down);
    else GameKeyEvent(scan, down);
    if (g_cfg.logKeys && (g_cfg.logKeys > 1 || g_keyLogCount < 300)) {
        ++g_keyLogCount;
        Log("key %s: %s vk=0x%02X scan=0x%02X%s", down ? "down" : "up  ", kPadNames[i], vk, scan, g_menuActive ? " (menu)" : "");
    }
}

// ---------------------------------------------------------------- v0.12: interrogation -> shield
// The game keeps 0x7E2DBC (current interrogation) set while you hold the broken enemy as a shield, so
// the interrogation boost stayed on for the normal camera. The v0.11 log shows the real marker: during
// the interrogation the player's animation set is 8 (or 9 for environment ones); when the enemy breaks
// it changes to 6 = holding a human shield (g_holdingHostage). So: interrogation running + holding a
// shield = shield phase = normal camera, [Hostage] buttons. (v0.11 used the prompts - they flicker.)
static bool g_shieldPhaseLogged = false;
static bool InterrogationShieldMode()
{
    bool on = *(volatile DWORD*)kCurrentInterrogation != 0 && g_holdingHostage;
    if (on != g_shieldPhaseLogged) {
        g_shieldPhaseLogged = on;
        Log(on ? "interrogation: enemy broken, held as shield - boost off" : "interrogation: shield phase over");
    }
    return on;
}
// force phase = interrogation running and the enemy not (yet) a shield: [Interrogation] buttons + boost
// v1.99d diag: every object within 5 m of the player at an interrogation start - type, position, mesh, bone names
static void NearObjectScan()
{
    static int runs = 0; if (runs++ >= 3) return;
    __try {
        DWORD pl = *(volatile DWORD*)0x6B70FC; if (!pl) return;
        float pp[3] = { *(volatile float*)(pl + 0x1C), *(volatile float*)(pl + 0x20), *(volatile float*)(pl + 0x24) };
        int n = 0;
        for (int i = 0; i < 0x800 && n < 25; ++i) {
            DWORD o = *(volatile DWORD*)(0x76DAE8 + i * 4); if (!o || o == pl) continue;
            float dx = *(volatile float*)(o + 0x1C) - pp[0], dy = *(volatile float*)(o + 0x20) - pp[1], dz = *(volatile float*)(o + 0x24) - pp[2];
            if (dx * dx + dy * dy + dz * dz > 25.0f) continue;
            ++n;
            char names[400] = ""; size_t nl = 0;
            __try {
                DWORD mesh = *(volatile DWORD*)(o + 0x94), skel = mesh ? *(volatile DWORD*)(mesh + 0x474) : 0;
                if (skel) {
                    int nb = *(volatile int*)(skel + 0x48) + *(volatile int*)(skel + 0x4C); DWORD recs = *(volatile DWORD*)(skel + 0x50);
                    for (int b = 0; b < nb && b < 12 && recs && nl < sizeof(names) - 40; ++b) nl += snprintf(names + nl, sizeof(names) - nl, "%s ", (const char*)(recs + 0x88 * b + 0x6C));
                }
            } __except (1) {}
            if (strstr(names, "wcpr-gear1")) __try {      // the wood chipper: its bones in world space
                DWORD mesh = *(volatile DWORD*)(o + 0x94), mats = *(volatile DWORD*)(mesh + 8);
                const volatile float* R = (const volatile float*)(o + 0x28);
                Log("wood chipper %08X rot rows (%.2f %.2f %.2f) (%.2f %.2f %.2f) (%.2f %.2f %.2f)", o, R[0], R[1], R[2], R[3], R[4], R[5], R[6], R[7], R[8]);
                for (int b = 0; b < 5 && mats; ++b) {
                    const volatile float* m = (const volatile float*)(mats + 0x30 * b);
                    float w[3]; for (int k = 0; k < 3; ++k) w[k] = m[9] * R[k] + m[10] * R[3 + k] + m[11] * R[6 + k] + *(volatile float*)(o + 0x1C + 4 * k);
                    Log("wood chipper bone %d: model %.2f %.2f %.2f -> world %.2f %.2f %.2f", b, m[9], m[10], m[11], w[0], w[1], w[2]);
                }
            } __except (1) {}
            Log("near object %08X slot %d: type %d at %.2f %.2f %.2f, mesh %08X, bones: %s", o, i, *(volatile int*)(o + 0x10),
                *(volatile float*)(o + 0x1C), *(volatile float*)(o + 0x20), *(volatile float*)(o + 0x24), *(volatile DWORD*)(o + 0x94), names);
        }
        Log("near objects: %d within 5 m", n);
    } __except (1) { Log("near objects: scan raised an exception"); }
}
static bool InterrogationForcePhase()
{
    return *(volatile DWORD*)kCurrentInterrogation != 0 && !g_holdingHostage;
}
static bool InterrogationActiveForPhoto() { __try { return *(volatile DWORD*)kCurrentInterrogation != 0; } __except (1) { return false; } }

// ---------------------------------------------------------------- v0.28: console-style interrogation stick
// 0x4D2620 (called by the interrogation update 0x4D2B40 every 16 ms) turns mouse up/down movement into a
// PRETEND stick at 0x7E2E98: it adds the movement, lets it drift back to 0 (x 0.95) and clamps it to -1..1.
// That pretend stick is the input: types 0/1 use it directly as the position (like a real stick held still).
//   004D270D  8B 15 98 2E 7E 00   MOV EDX,[0x7E2E98]   <- we jump out here
//   004D2713  89 54 24 08         MOV [ESP+8],EDX      <- the working value (local_14)
// The hook hands back pretend stick + real right stick, clamped. The mouse / trackpad keeps working
// (the pretend stick is left untouched), and the stick behaves like the console: hold it halfway = halfway.
// Flags must survive: the TEST at 0x4D2703 is used by the JZ at 0x4D2717. The x87 stack is empty here.
static DWORD g_consoleStickOut = 0;
static int   g_consoleStickLogs = 0;

// v0.28.1: the stick is read EXACTLY like the Xbox version (default.xbe):
//  - stick reader 0x1890A0: each axis on its own, raw / 32768 (Y flipped so up = negative, same as SDL),
//    deadzone 0.30 per axis, then (|v| - 0.30) x 1.6666667, clamped to 1  -> full force at 90 % tilt.
//  - interrogation input 0x121B80: reads the right AND the left stick; the one moved last (> 0.1) is used.
//  - everything after that (the five interrogation types, the spring) is the same code as the PC's.
static float XboxAxis(float v)
{
    float a = fabsf(v);
    if (a < 0.30f) return 0.0f;
    float r = (a - 0.30f) * 1.6666667f;
    if (r > 1.0f) r = 1.0f;
    return v < 0 ? -r : r;
}

static int g_devPushVk = 0, g_devPullVk = 0;   // v1.99c rig: [Developer] InterrogationPushKey / InterrogationPullKey
static DWORD __cdecl ConsoleStickValue()
{
    static bool useLeft = false;
    float v = *(volatile float*)0x7E2E98;          // pretend stick from the mouse / trackpad
    {   // v1.99c rig: hold the pretend stick (push = +1, pull = -1)
        int k = (g_devPushVk && (GetAsyncKeyState(g_devPushVk) & 0x8000)) ? 1 : (g_devPullVk && (GetAsyncKeyState(g_devPullVk) & 0x8000)) ? -1 : 0;
        static int nl = 0, lastK = 0; if (k != lastK && nl < 30) { ++nl; Log("rig interrogation key: stick %d (pretend stick was %.2f, pad mode flag [0x6675F4] %d)", k, v, (int)*(volatile BYTE*)0x6675F4); } lastK = k;
        // 0x4D2620 zeroes the force while [0x6675F4] (pad mode) is set - the rig's keys switch it off while held
        {   // ... and its "pad stick active?" check (call 0x525C00 at 0x4D27BF) sets it again - answered "no" while held
            static BYTE orig[5]; static bool have = false, patched = false; BYTE* q = (BYTE*)0x4D27BF;
            if (!have && q[0] == 0xE8 && (DWORD)(0x4D27C4 + *(int*)(q + 1)) == 0x525C00) { memcpy(orig, q, 5); have = true; }
            if (have && (k != 0) != patched) {
                static const BYTE no[5] = { 0x32, 0xC0, 0x90, 0x90, 0x90 };   // xor al, al
                DWORD op; if (VirtualProtect(q, 5, PAGE_EXECUTE_READWRITE, &op)) { memcpy(q, k ? no : orig, 5); VirtualProtect(q, 5, op, &op); patched = k != 0; }
            }
        }
        {   // diag: the interrogation position (controller +0x1648, read by 0x4D2620) while a rig key / U is held
            DWORD ctl = *(volatile DWORD*)0x7CF804; static DWORD tl = 0; static int nd = 0;
            bool u = (GetAsyncKeyState('U') & 0x8000) != 0;
            if (ctl && (k || u) && GetTickCount() - tl > 300 && nd < 60) { tl = GetTickCount(); ++nd;
                Log("rig interrogation: pos +1648 %.3f, +1664 %.3f, +1668 %.3f, type %d", *(volatile float*)(ctl + 0x1648),
                    *(volatile float*)(ctl + 0x1664), *(volatile float*)(ctl + 0x1668), (int)*(volatile BYTE*)(*(volatile DWORD*)0x7E2DBC + 8)); }
            if (ctl && u) { float p = *(volatile float*)(ctl + 0x1648) + 0.04f; if (p > 1.0f) p = 1.0f; *(volatile float*)(ctl + 0x1648) = p; }
        }
        if (k) { *(volatile BYTE*)0x6675F4 = 0; float f = (float)k; return *(DWORD*)&f; }
    }
    if (g_cfg.consoleStick && g_pad && !g_enhOpen && !g_photo && InterrogationForcePhase()) {   // v0.50.1: not in photo mode
        float ry = XboxAxis(Axis(SDL_GAMEPAD_AXIS_RIGHTY));
        float ly = g_cfg.interrogationLeftStick ? XboxAxis(Axis(SDL_GAMEPAD_AXIS_LEFTY)) : 0.0f;
        if (useLeft) { if (fabsf(ry) > 0.1f) useLeft = false; }
        else         { if (fabsf(ly) > 0.1f) useLeft = true; }
        float s = useLeft ? ly : ry;
        v += s;
        if (v < -1.0f) v = -1.0f;
        if (v >  1.0f) v =  1.0f;
        if (g_consoleStickLogs < 40 && fabsf(s) > 0.5f) {
            static DWORD t0 = 0;
            if (GetTickCount() - t0 > 500) { t0 = GetTickCount(); ++g_consoleStickLogs;
                Log("console stick (%s): stick %.2f + mouse %.2f -> %.2f", useLeft ? "left" : "right", s, *(volatile float*)0x7E2E98, v); }
        }
    }
    DWORD out; memcpy(&out, &v, 4);
    return out;
}

static __declspec(naked) void Hook_ConsoleStick()
{
    __asm {
        pushfd
        pushad
        call ConsoleStickValue
        mov  g_consoleStickOut, eax
        popad
        popfd
        mov  edx, g_consoleStickOut
        push 0x4D2713
        ret
    }
}

static void InstallConsoleStick()
{
    BYTE* p = (BYTE*)0x4D270D;
    static const BYTE want[] = { 0x8B, 0x15, 0x98, 0x2E, 0x7E, 0x00, 0x89, 0x54, 0x24, 0x08 };
    if (memcmp(p, want, sizeof(want)) != 0) { Log("console stick: 0x4D270D not as expected - skipped"); return; }
    DWORD old; VirtualProtect(p, 6, PAGE_EXECUTE_READWRITE, &old);
    p[0] = 0xE9; *(LONG*)(p + 1) = (LONG)((DWORD)Hook_ConsoleStick - (0x4D270D + 5)); p[5] = 0x90;
    VirtualProtect(p, 6, old, &old);
    Log("console stick hook installed (interrogations: right stick like the console, %s)", g_cfg.consoleStick ? "on" : "off in the ini");
}
static int VkToScan(int vk);
static void UpdateFooterLabels();
static void UpdateHitRumble();
static void UpdateQuickKillRumble();
static void GorePendingUpdate();   // v0.46.3
static bool ScheduleQuickKillRumble(const char* sound);
static void ImpactRumble(int sound);
static bool EnvKillSound(int sound);
static void UpdateEnvKillPulses();
static void EnhUpdate();              // v0.20: in-game enhancements menu (open / navigate / close)

// v0.11: the game's Help action (0x20, shown during interrogations) is bound to F1, which other
// plugins also use. Move it to [Settings] HelpKey (bindings: player object 0x7CF804 + 0x224, 16 bytes
// per action, key at +0x28). HelpKey=F1 puts it back, HelpKey=NONE leaves the game's binding alone.
static void ApplyHelpKey()
{
    if (!g_cfg.helpKeyScan) return;
    if (g_cfg.helpKeyScan < 0) {
        int vk = -g_cfg.helpKeyScan;
        g_cfg.helpKeyScan = VkToScan(vk);
        Log("help key: game's Help action -> scan code 0x%02X", g_cfg.helpKeyScan);
        if (!g_cfg.helpKeyScan) return;
    }
    __try {
        DWORD so = *(volatile DWORD*)0x7CF804;
        if (!so) return;
        volatile int* k = (volatile int*)(so + 0x224 + 0x28 + 0x20 * 16);
        if (*k != g_cfg.helpKeyScan) {
            Log("help key: binding was 0x%02X, set to 0x%02X", *k, g_cfg.helpKeyScan);
            *k = g_cfg.helpKeyScan;
        }
    } __except (1) {}
}

// v1.55 (tester: D-pad holster only worked after binding it in the game's own controls menu): retail PC ships the
// Holster action (6, controls-menu row "Holster", table 0x620A2C) with NO key - the readme's list has none either - so
// the pad's "H" did nothing. Each action has two key slots (+0x28 / +0x2C, scan code, -1 = empty on retail; read by 0x45AA10).
// [Settings] HolsterKey (default H) is added to an empty slot of Holster, unless that key already does something else
// (then nothing is changed). A key the player set in the game's menu is kept. NONE = leave the game alone.
static void ApplyHolsterKey()
{
    static int s_logged = 0;
    if (!g_cfg.holsterKeyScan) return;
    if (g_cfg.holsterKeyScan < 0) {
        g_cfg.holsterKeyScan = VkToScan(-g_cfg.holsterKeyScan);
        if (!g_cfg.holsterKeyScan) return;
    }
    __try {
        DWORD so = *(volatile DWORD*)0x7CF804;
        if (!so) return;
        volatile int* b = (volatile int*)(so + 0x224 + 0x28);     // action a: b[a*4] = key slot 1, b[a*4+1] = slot 2
        const int kHolster = 6, sc = g_cfg.holsterKeyScan;
        if (b[kHolster * 4] == sc || b[kHolster * 4 + 1] == sc) return;
        for (int a = 0; a < 0x22; ++a) {
            if (a != kHolster && (b[a * 4] == sc || b[a * 4 + 1] == sc)) {
                if (!(s_logged & 1)) { s_logged |= 1; Log("holster key: scan 0x%02X is already used by action %d - Holster left as the game has it", sc, a); }
                return;
            }
        }
        int slot = b[kHolster * 4] <= 0 ? 0 : b[kHolster * 4 + 1] <= 0 ? 1 : -1;   // empty = -1 (0 also skipped by the game)
        if (slot < 0) {
            if (!(s_logged & 2)) { s_logged |= 2; Log("holster key: both Holster slots are taken (0x%02X, 0x%02X) - left alone", b[kHolster * 4], b[kHolster * 4 + 1]); }
            return;
        }
        b[kHolster * 4 + slot] = sc;
        Log("holster key: game's Holster action had %s - scan 0x%02X added (slot %d)",
            slot == 0 ? "no key" : "another key only", sc, slot + 1);
    } __except (1) {}
}

// ---------------------------------------------------------------- v0.40: Developer page (the console switches)
// The Xbox / PS2 builds have a developer console (228 commands). The PC build dropped the console but KEPT the game code
// behind many switches - the variables are read and never written on PC (found by matching the Xbox code, see
// notes\CUT_CONTENT_CATALOG.md section 24). These are set from here every frame:
//   Big_head_mode         byte 0x7CF81C  (bone 8 = head scaled x2.5, FUN 0x532FF0)
//   Old_style_reticle     byte 0x7D1110  (FUN around 0x4C5CD8)
//   No_respawn            byte 0x7EEE40  (enemy spawner, 0x4DFE22)
//   Unlimited_env_actions byte 0x7D10CC  (0x4C3E30 / 0x4C3E60: env kills never used up)
//   Hud_disabled          byte 0x736738  (HUD main 0x465600, score 0x46B30C)
//   invulnerable          player flags +0x84 bit 4 (Xbox +0x80; 7 damage checks on both)
//   slaughter_cheat       player +0x168C = 20.0 (slaughter meter full, Xbox code 0x101287)
//   slowmo                time scale float 0x6769FC (1 = normal, bigger = slower)
//   show_hud_map          byte 0x7369D0  (v1.162: REMOVED - draws nothing on PC, RF2 leftover; HUD map / radar drawer 0x466350, called by the HUD every frame; draws with
//                         lines, no textures; sub-parts gated by 0x61FAD4 / 0x61FAD5 = on by default)
//   display_music_name    byte 0x70FCE0  ("Current song: %s" pickup-style message at 0x4609BB)
//   toggle_crouch_mode    player +0x46F byte (1 = press to toggle) + +0x298 dword (-1 / 0); readers 0x4AD4D0 0x4BE965 0x4C0732
//   toggle_zoom_mode      player +0x470 byte + +0x468 dword (same pattern, Xbox handler 0x12DA00)
int          g_devLogBones = 0;   // v0.50.1: [Developer] LogBones - bone / placement readout + L3+R3 player dumps
static int   g_devNoRagdoll = 0;   // v1.70: [Developer] NoRagdolls (Xbox console Use_ragdoll off)
static int   g_devBigHead = 0, g_devOldReticle = 0, g_devNoRespawn = 0, g_devUnlimitedEnv = 0, g_devHudOff = 0;
static int   g_devInvuln = 0, g_devSlaughter = 0, g_devSongNames = 0, g_devCrouchToggle = 0, g_devZoomToggle = 0;
static float g_devSlowmo = 1.0f;
extern int g_levelPoolMB;        // v0.58: defined with PatchLevelPools
static int   g_bwFilter = 0;     // v1.15: default Off (user: most players do not want it); ours wins. 0 off, 1 on, 2 game / other mods. v0.58: [Display] BlackWhite: environment kills in black & white (v0.63: kills only)
static int   g_interKillScore = 0; // v0.66: [Gameplay] InterrogationKillScore 0 unchanged, 1 penalty (retail), 2 none, 3 bonus
static int   g_achOn = 1;        // v0.68: [Achievements] Enabled
static int   g_achTabShow = 1;   // v1.46 (user, temporary): [Achievements] ShowTab - 0 hides the Achievements tab (test builds)
static int   g_bwSlaughter = 1;  // v1.14: default On. 0 off, 1 on, 2 game / other mods. v0.63: [Display] BlackWhiteSlaughter: Slaughter mode in black & white
static int   g_devForceBW = 0;   // v0.63 debug: [Developer] ForceBlackWhite=1 keeps the B&W screen on (seam test; not in the menu)
static int   g_devHudKey = 0;    // v0.50.5: [Developer] HudToggle 0 off, 1-4 = hold LB + D-pad Up / Down / Left / Right
static int   g_devHudVk = 0;     // v0.50.5: [Developer] HudToggleKey = any keyboard key (F8, H, NUMPAD5 ...), empty = none
static void HudToggleFrame()
{
    static bool was = false, keyWas = false;
    if (g_devHudVk && !g_enhOpen) {   // a keyboard key (on the Deck: put it on any button with Steam Input)
        bool k = false;
        HWND w = GetForegroundWindow(); DWORD pid = 0;
        if (w) GetWindowThreadProcessId(w, &pid);
        if (pid == GetCurrentProcessId()) k = (GetAsyncKeyState(g_devHudVk) & 0x8000) != 0;
        if (k && !keyWas) { g_devHudOff = !g_devHudOff; Log("dev: HUD %s (key %02X)", g_devHudOff ? "off" : "on", g_devHudVk); }
        keyWas = k;
    }
    if (g_devHudKey < 1 || g_devHudKey > 4 || g_enhOpen) { was = false; return; }
    static const int dp[4] = { P_DUP, P_DDOWN, P_DLEFT, P_DRIGHT };
    int b = dp[g_devHudKey - 1];
    bool on = g_raw[P_LB] && g_raw[b];
    if (on && !was) {
        g_devHudOff = !g_devHudOff;
        Log("dev: HUD %s (LB + %s)", g_devHudOff ? "off" : "on", kPadNames[b]);
    }
    if (on) { g_padIgnore[b] = true; g_down[b] = false; }   // the D-pad press does not switch weapons
    was = on;
}
// v0.60: the env-kill finish writes 1 to the B&W byte with "mov byte ptr [0x70E231], 1" (0x4D84EB, immediate at
// 0x4D84F1). ermaccer's PunisherPlugin (bDisableBlackWhiteFilterOnKills = true) sets that immediate to 0 at start,
// which beat our "On" (Deck test Nov 14: no B&W on interrogation kills). Our option now owns the immediate.
// v0.63: two switches. The game turns the black & white screen (byte 0x70E231) on in two places, each a
// "mov byte ptr [0x70E231], 1": env-kill finish 0x4D84EB (FUN_004D8150) and Slaughter-mode start 0x4C165B
// (FUN_004C0480). Each option owns the immediate of its own instruction (code bytes checked first). Clearing
// (slaughter end 0x4B84C0 / 0x4B9480, 0x4B7D20) is left to the game.
// v1.13: mode 2 = "Game / other mods": the byte is left as the game or another mod (ermaccer's PunisherPlugin
// bDisableBlackWhiteFilterOnKills) set it; if we had changed it, the value from before our first change goes back.
static void BwImm(DWORD at, int mode, const char* what)
{
    static BYTE orig[2]; static bool wrote[2];
    int k = at == 0x4D84EB ? 0 : 1;
    volatile BYTE* p = (volatile BYTE*)(at + 6);
    if (*(volatile WORD*)at != 0x05C6 || *(volatile DWORD*)(at + 2) != 0x0070E231) return;   // not the US exe code
    BYTE want;
    if (mode == 2) {
        if (!wrote[k]) {                                   // never touched: the game / other mods own it
            static bool said[2];
            if (!said[k] && *p != 1) { said[k] = true; Log("black & white %s: off - left as another mod set it (Game / other mods)", what); }
            orig[k] = *p; return;
        }
        want = orig[k];
    } else want = (BYTE)(mode ? 1 : 0);
    if (!wrote[k]) orig[k] = *p;
    if (*p == want) return;
    BYTE was = *p;
    DWORD old;
    if (!VirtualProtect((void*)p, 1, PAGE_EXECUTE_READWRITE, &old)) return;
    *p = want; wrote[k] = true;
    VirtualProtect((void*)p, 1, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)at, 7);
    static int logged = 0;
    if (logged++ < 8) Log("black & white %s: %s (byte %08X = %d%s)", what, want ? "on" : "off", at + 6, want,
                          (want && !was) ? ", was 0 - another mod had switched it off" : "");
}
// v0.66 (tester tester): interrogation kills cost points. The score code (FUN_004BA600) uses a multiplier for that
// kill type: "mov dword ptr [esp+0x14], 1.0" at 0x4BA9B2 (immediate 0x4BA9B6) x a negative table value.
// ermaccer's PunisherPlugin bDisableNegativePoints writes -2.0 there (= double the amount as a bonus).
// 0 = leave it (game / other mods), 1 = 1.0 retail penalty, 2 = 0.0 no points, 3 = -1.0 the same amount as a bonus.
static void InterKillScore()
{
    if (g_interKillScore <= 0 || g_interKillScore > 3) return;
    static const float k[4] = { 1.0f, 1.0f, 0.0f, -1.0f };
    if (*(volatile DWORD*)0x4BA9B2 != 0x142444C7) return;   // mov dword ptr [esp+0x14], imm32 - not the US exe code
    volatile float* p = (volatile float*)0x4BA9B6;
    if (*p == k[g_interKillScore]) return;
    DWORD old;
    if (!VirtualProtect((void*)p, 4, PAGE_EXECUTE_READWRITE, &old)) return;
    *p = k[g_interKillScore];
    VirtualProtect((void*)p, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)0x4BA9B2, 8);
    static int logged = 0;
    if (logged++ < 4) Log("interrogation kill score: multiplier %.1f (%s)", k[g_interKillScore],
                          g_interKillScore == 1 ? "penalty" : g_interKillScore == 2 ? "no points" : "bonus");
}
// v0.81 (tester tester): Frank's shadow goes faint with a wide FOV or the camera far back. The shadow draw
// (FUN_0053EC80, called from the "Render shadows" step of FUN_004A0A10) gives each shadow caster a distance from the
// camera (FUN_00512C10: camera distance / 0x913514 * 0x91351C - so a wider FOV counts as further away). Below
// the float at 0x677618 (5.0, only read: 0x53E857 + 0x53EC80) the real shadow (render-to-texture) is drawn; from
// 0.75 x that it fades into the faint round blob (simple_shadow.tga). [Display] ShadowDistance = that float in m.
static int g_shadowDist = 12;
static void ShadowDistFrame()
{
    static int state = 0;                                  // 0 = not checked, 1 = ok, 2 = not the US exe value
    volatile float* p = (volatile float*)0x677618;
    if (state == 0) {
        state = (*p == 5.0f) ? 1 : 2;
        if (state == 2) Log("shadow distance: 0x677618 is %.3f, not the game's 5.0 - left alone", *p);
    }
    if (state != 1) return;
    int d = g_shadowDist < 5 ? 5 : (g_shadowDist > 40 ? 40 : g_shadowDist);
    if (*p != (float)d) {
        *p = (float)d;
        static int logged = 0;
        if (logged++ < 6) Log("shadow distance: %d m (game 5)", d);
    }
}
// v1.167 (user, Dec 8: fan / heat on the Deck, game showed 63 fps with no limit): Frame cap. The game's own limiter
// 0x524A90 (every frame) Sleep()s until the frame took at least [0x676A00] seconds (init 1/120 at 0x524A64; no busy-wait,
// one Sleep then the frame is accepted with dt = that minimum, so game speed stays right). [Display] FrameCap writes
// 1 / fps there: 0 = Off (the game's 120), 1 = 60, 2 = 50, 3 = 40, 4 = 30. Works in Desktop Mode and on Windows too.
static int g_frameCap = 0;
static void BodiesApply();                                 // v1.168 (below, next to PatchByte)
static const int kFrameCapFps[5] = { 120, 60, 50, 40, 30 };
static void FrameCapFrame()
{
    static int state = 0;                                  // 0 = not checked, 1 = ok, 2 = not the US exe value
    volatile float* p = (volatile float*)0x676A00;
    if (state == 0) {
        if (*p == 0.0f) return;                            // the limiter has not set it up yet
        state = (fabsf(*p - 1.0f / 120.0f) < 1e-6f) ? 1 : 2;
        if (state == 2) Log("frame cap: 0x676A00 is %.6f, not the game's 1/120 - left alone", *p);
    }
    if (state != 1) return;
    int k = (g_frameCap >= 0 && g_frameCap <= 4) ? g_frameCap : 0;
    float want = 1.0f / (float)kFrameCapFps[k];
    if (*p != want) {
        *p = want;
        static int logged = 0;
        if (logged++ < 6) Log("frame cap: %s (minimum frame time %.2f ms)", k ? "on" : "off - the game's own 120 fps", want * 1000.0f);
    }
}
static void BwKillByte()
{
    static int lastK = -1, lastS = -1;
    BwImm(0x4D84EB, g_bwFilter, "environment kills");
    BwImm(0x4C165B, g_bwSlaughter, "Slaughter mode");
    // switched off while the screen is black & white -> back to colour now (not every frame: the other one may be on)
    if ((lastK == 1 && !g_bwFilter) || (lastS == 1 && !g_bwSlaughter)) *(volatile BYTE*)0x70E231 = 0;
    lastK = g_bwFilter; lastS = g_bwSlaughter;
}
// v0.72: when an interrogation starts, log whether the hit / kill effect files the env kills use are loaded in this
// level (-1 = the level file does not have it -> no blood). Casket hit blood needs env_kill_cskt_hit.rxe in Mort1.vpp.
static void EnvFxCheck()
{
    static DWORD last = 0;
    DWORD grp = *(volatile DWORD*)0x7E2DBC;
#ifdef EC_RELEASE
    grp = 0;                                               // test log - not in the release
#endif
    if (grp && grp != last) {
        static const char* names[] = { "env_kill_cskt_hit", "env_kill_cskt_slm", "env_kill_semi", "blood_hit_0", "blood_hit_2" };
        char b[256]; int o = snprintf(b, sizeof(b), "interrogation start: kill effect id %d; effects loaded:", *(volatile int*)(grp + 0x20));
        for (const char* n : names) o += snprintf(b + o, sizeof(b) - o, " %s=%d", n, ((int (__cdecl*)(const char*))0x40E440)(n));
        Log("%s", b);
    }
    last = grp;
}
// v1.118 research logs (no gameplay change):
// (1) Slaughter session: start / end of every Slaughter mode (player record +0x1F3), seconds (game clock 0x676BCC),
//     meter at start, total refill (kills) and total drain, and the drain rate in seconds with no refill. Retail drain =
//     1.25 / s (0x4BB45A), meter max 20 -> 16 s. A different rate with the "Longer Slaughter Mode" upgrade bought =
//     the upgrade works.
// (2) Level materials: the level's material table [[0x75DA10]+0x24], count +0x28, 0x44 each, flags +0x24. The Xbox
//     renderer has per-pixel lighting for 0x4000, specular for 0x8000, bump mask for 0x1000|0x4000|0x8000 (Xbox
//     0x17B9A0); PC 0x51ADC0 draws them without. Logged once per level: how many materials would use them.
static void ResearchLogTick(DWORD pl)
{
    static int inSl = 0; static DWORD t0 = 0, tQuiet = 0; static float m0 = 0, last = 0, up = 0, down = 0, quietDown = 0;
    DWORD now = *(volatile DWORD*)0x676BCC;
    if (pl) {
        int sl = *(volatile BYTE*)(pl + 0x1F3) ? 1 : 0;
        float m = *(volatile float*)(pl + 0x168C);
        if (sl && !inSl) { t0 = now; tQuiet = 0; m0 = last = m; up = down = quietDown = 0; }
        else if (sl) {
            float dm = m - last;
            if (dm > 0.0001f) up += dm;
            else if (dm < -0.0001f) { down -= dm; quietDown -= dm; }
            last = m;
        }
        if (sl && inSl && tQuiet == 0) tQuiet = now;
        if (!sl && inSl) {
            float secs = (now - t0) / 1000.0f;
            float qs = tQuiet ? (now - tQuiet) / 1000.0f : 0;
            Log("slaughter session: %.1f s, meter at start %.2f (max %.0f), refilled %.2f, drained %.2f -> about %.2f per second "
                "(retail 1.25 = 16 s for a full meter; a different value with Longer Slaughter Mode bought = the upgrade works)",
                secs, m0, *(volatile float*)0x666E98, up, down, qs > 0.5f ? quietDown / qs : 0.0f);
        }
        inSl = sl;
    }
    static DWORD lastTbl = 0; static int lastCnt = -1;
    DWORD lv = *(volatile DWORD*)0x75DA10;
    if (!lv) return;
    DWORD tbl = *(volatile DWORD*)(lv + 0x24); int cnt = *(volatile int*)(lv + 0x28);
    if (!tbl || cnt <= 0 || cnt > 100000 || (tbl == lastTbl && cnt == lastCnt)) return;
    lastTbl = tbl; lastCnt = cnt;
    int pp = 0, sp = 0, bm = 0, bump = 0;
    for (int i = 0; i < cnt; ++i) {
        DWORD f = *(volatile DWORD*)(tbl + i * 0x44 + 0x24);
        if (f & 0x4000) ++pp;
        if (f & 0x8000) ++sp;
        if (f & 0x1000) ++bump;
        if ((f & 0x1000) && (f & 0xC000)) ++bm;
    }
    Log("level materials: %d - Xbox-only lighting would apply to %d (per-pixel light 0x4000), %d (specular 0x8000), "
        "%d (bump 0x1000; %d with a bump mask)", cnt, pp, sp, bump, bm);
}
static void DevApply()
{
    static int lastInvuln = 0;
    __try { EnvFxCheck(); } __except (1) {}
    static float lastSlow = 1.0f;
    __try {
        *(volatile BYTE*)0x7CF81C = (BYTE)(g_devBigHead ? 1 : 0);
        *(volatile BYTE*)0x6776C8 = (BYTE)(g_devNoRagdoll ? 0 : 1);   // v1.70: ragdoll master switch (read only by 0x552010)
        *(volatile BYTE*)0x7D1110 = (BYTE)(g_devOldReticle ? 1 : 0);
        *(volatile BYTE*)0x7EEE40 = (BYTE)(g_devNoRespawn ? 1 : 0);
        *(volatile BYTE*)0x7D10CC = (BYTE)(g_devUnlimitedEnv ? 1 : 0);
        *(volatile BYTE*)0x736738 = (BYTE)((g_devHudOff || (g_photo && !PhotoHeld())) ? 1 : 0);   // v1.19 / v1.29: not while paused
        if (g_devForceBW) *(volatile BYTE*)0x70E231 = 1;
        InterKillScore();                                  // v0.66
        ShadowDistFrame();                                 // v0.81
        FrameCapFrame();                                   // v1.167
        BodiesApply();                                     // v1.168 (does nothing unless the setting changed)
        BwKillByte();                                      // v0.63: kills / Slaughter mode switches (v0.60: beats PunisherPlugin)
        *(volatile BYTE*)0x70FCE0 = (BYTE)(g_devSongNames ? 1 : 0);
        {   // v0.50.5: env quick kills (fryer, stove, fuse box ...) use a spot trigger whose use count (+0x58) reaches its
            // limit (+0x54); the spot finder 0x4C1DA0 then skips it (jg at 0x4C216B). Unlimited_env_actions only
            // reset the count after env INTERROGATIONS. With the option on, the "used up" jump is NOPed.
            static int envPatched = 0;
            if (g_devUnlimitedEnv != envPatched) {
                static const BYTE jg[6] = { 0x0F, 0x8F, 0x71, 0x03, 0x00, 0x00 }, nop[6] = { 0x90, 0x90, 0x90, 0x90, 0x90, 0x90 };
                BYTE* at = (BYTE*)0x4C216B;
                if (!memcmp(at, g_devUnlimitedEnv ? jg : nop, 6)) {
                    DWORD old; VirtualProtect(at, 6, PAGE_EXECUTE_READWRITE, &old);
                    memcpy(at, g_devUnlimitedEnv ? nop : jg, 6);
                    VirtualProtect(at, 6, old, &old);
                    Log("dev: env quick-kill spots %s", g_devUnlimitedEnv ? "never used up" : "back to normal");
                } else Log("dev: env quick-kill spot check not as expected - skipped");
                envPatched = g_devUnlimitedEnv;
            }
            // v0.50.8: user test - env QUICK-KILL spots still stayed used up (the hostage path does not reach 0x4C216B;
            // the glow / prompt 0x46AFD5 and the event handlers 0x4EA4DA.. check the same count). So: reset the use
            // count (+0x58) of every Environment_Action (event list 0x7EEEDC, count 0x7EEED8, type +0x48 == 0x33)
            // while nothing is running (no interrogation, no env kill group 0x7D112C, player record +0x1600 == -1).
            if (g_devUnlimitedEnv) {
                DWORD rec = *(volatile DWORD*)0x7CF804;
                int n = *(volatile int*)0x7EEED8;
                bool idle = rec && *(volatile int*)(rec + 0x1600) == -1 && !*(volatile DWORD*)kCurrentInterrogation
                            && !*(volatile DWORD*)0x7D112C;
                static int resetLogs = 0;
                if (idle && n > 0 && n < 4096) {
                    for (int i = 0; i < n; ++i) {
                        DWORD ev = ((volatile DWORD*)0x7EEEDC)[i];
                        if (!ev || *(volatile int*)(ev + 0x48) != 0x33) continue;
                        int used = *(volatile int*)(ev + 0x58);
                        if (used > 0) {
                            if (resetLogs < 10) { ++resetLogs; Log("dev: env spot %08X used %d of %d -> reset", ev, used, *(volatile int*)(ev + 0x54)); }
                            *(volatile int*)(ev + 0x58) = 0;
                        }
                    }
                }
                // ... and the trigger box that lists the spot (e.g. zoo3 altar "Stab_Kill_Trigger" 0x800044): trigger
                // +0x24C = times fired, +0x250 = max (-1 = no limit); 0x4F8BD0 ignores a box that reached its max.
                // Triggers = list at sentinel 0x7EFA08 (next +0x238); links +0x26C (handle, type), count +0x270.
                if (idle) {
                    typedef DWORD(__cdecl* EvFromHandle_t)(DWORD);
                    DWORD tr = *(volatile DWORD*)(0x7EFA08 + 0x238);
                    for (int guard = 0; tr && tr != 0x7EFA08 && guard < 8192; ++guard, tr = *(volatile DWORD*)(tr + 0x238)) {
                        int fired = *(volatile int*)(tr + 0x24C), mx = *(volatile int*)(tr + 0x250);
                        if (fired <= 0 || mx <= 0 || fired < mx) continue;
                        int nl = *(volatile int*)(tr + 0x270);
                        DWORD links = *(volatile DWORD*)(tr + 0x26C);
                        bool spot = false;
                        for (int j = 0; j < nl && j < 64 && links && !spot; ++j) {
                            if (((volatile DWORD*)links)[j * 2 + 1] != 0) continue;
                            DWORD ev = ((EvFromHandle_t)0x4EF5C0)(((volatile DWORD*)links)[j * 2]);
                            spot = ev && *(volatile int*)(ev + 0x48) == 0x33;
                        }
                        if (!spot) continue;
                        if (resetLogs < 20) { ++resetLogs; Log("dev: env spot trigger box %08X fired %d of %d -> reset", tr, fired, mx); }
                        *(volatile int*)(tr + 0x24C) = 0;
                    }
                }
            }
        }
        // v0.50.5: invulnerable is a flag of the Punisher's ENTITY (0x6B70FC, +0x84 bit 4 = the flag the level event
        // "Invulnerable" sets; damage checks e.g. 0x42F19D / 0x4AC2EC). v0.40-v0.50.4 wrote it into the player
        // record 0x7CF804 instead (= no effect).
        {
            DWORD ent = *(volatile DWORD*)0x6B70FC;
            if (ent) {
                volatile DWORD* fl = (volatile DWORD*)(ent + 0x84);
                if (g_devInvuln) *fl |= 4;
                else if (lastInvuln) *fl &= ~4u;
            }
        }
        DWORD pl = *(volatile DWORD*)0x7CF804;
        __try { ResearchLogTick(pl); } __except (1) {}     // v1.118
        if (pl) {
            if (g_devSlaughter) *(volatile float*)(pl + 0x168C) = 20.0f;
            static int lastCrouch = -1, lastZoom = -1;
            if (g_devCrouchToggle != lastCrouch || *(volatile BYTE*)(pl + 0x46F) != (BYTE)g_devCrouchToggle) {
                *(volatile BYTE*)(pl + 0x46F) = (BYTE)g_devCrouchToggle;
                *(volatile int*)(pl + 0x298) = g_devCrouchToggle ? -1 : 0;
                lastCrouch = g_devCrouchToggle;
            }
            if (g_devZoomToggle != lastZoom || *(volatile BYTE*)(pl + 0x470) != (BYTE)g_devZoomToggle) {
                *(volatile BYTE*)(pl + 0x470) = (BYTE)g_devZoomToggle;
                *(volatile int*)(pl + 0x468) = g_devZoomToggle ? -1 : 0;
                lastZoom = g_devZoomToggle;
            }
        }
        lastInvuln = g_devInvuln;
        if (!g_photo && (g_devSlowmo != 1.0f || lastSlow != 1.0f)) *(volatile float*)0x6769FC = g_devSlowmo;
        lastSlow = g_devSlowmo;
    } __except (1) {}
}
static void SendKeys()
{
    DevApply();
    UpdateMenuDirections();
    EnhUpdate();                          // v0.20 (if the menu is open, g_down is all false -> keys released)
    for (int i = 0; i < P_COUNT; ++i) {
        const Target* t = &g_cfg.map[i];
        if (g_menuActive && g_cfg.menuMap[i].kind != T_NONE) t = &g_cfg.menuMap[i];
        else if (InterrogationForcePhase() && g_cfg.interMap[i].kind != T_NONE) t = &g_cfg.interMap[i];
        else if (g_holdingHostage && g_cfg.hostageMap[i].kind != T_NONE) t = &g_cfg.hostageMap[i];
        int want = (t->kind == T_KEY && g_down[i]) ? t->value : 0;
        // a held button keeps the key it started with (e.g. B pressed in a menu = Esc until released,
        // even if the menu closes meanwhile - otherwise it would turn into a dodge)
        if (g_down[i] && g_keySentVk[i]) want = g_keySentVk[i];
        if (want != g_keySentVk[i]) {
            if (g_keySentVk[i]) SendKeyNow(i, g_keySentVk[i], 0);
            if (want) SendKeyNow(i, want, 1);
            g_keySentVk[i] = want;
        }
    }
}

// ---------------------------------------------------------------- mouse injection (DirectInput)
static const GUID kGUID_SysMouse = { 0x6F1D2B60, 0xD5A0, 0x11CF, { 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 } };

typedef HRESULT (WINAPI* DI8Create_t)(HINSTANCE, DWORD, REFIID, LPVOID*, void*);
typedef HRESULT (WINAPI* CreateDevice_t)(void*, REFGUID, void**, void*);
typedef HRESULT (WINAPI* GetDeviceState_t)(void*, DWORD, LPVOID);
typedef HRESULT (WINAPI* GetDeviceData_t)(void*, DWORD, LPVOID, LPDWORD, DWORD);
static DI8Create_t      o_DI8Create = nullptr;
static CreateDevice_t   o_CreateDevice = nullptr;
static GetDeviceState_t o_GetDeviceState = nullptr;
static GetDeviceData_t  o_GetDeviceData = nullptr;
static void* g_mouse = nullptr;

static bool g_wasInterrogating = false;
static void NooseBloodTick(bool interrogating);   // v1.131
static void NooseAnimTick(bool interrogating);    // v1.138
static float g_accX = 0, g_accY = 0;       // sub-count remainder of stick movement
static DWORD g_seq = 0x40000000;

// ---------------------------------------------------------------- v0.52: console aim assist (Xbox / PS2), PC lost it
// Catalog 27.9 + 30: the PC still picks a target (player record *(0x7CF804) +0x56C = target handle, -1 none; object =
// 0x4A9460(handle), position +0x1C) but never applies the console's
//   (a) aim friction: look speed lowered by 2/30 per frame while on the target, floor 0.9 - (dist - 1) x 0.0571,
//       recovering off target;  (b) magnetism: the heading follows the target, rate 2 - (dist - 1) / 7, none beyond
//       15 m;  (c) turn ramp: stick past 0.99 -> look speed 1x -> 3.25x over 0.4 s (1.67x while friction is on).
// Done here on the right stick. Magnetism needs mouse counts per radian of turn: measured live from the player's own
// turning (yaw change of the camera 0x67AB78 vs counts sent), used only once it is stable.
static int   g_aimAssist = 0;           // [Settings] AimAssist (Controls page)
static float g_aimMagnet = 1.0f;       // [Settings] AimMagnetStrength (ini only)
static float g_aaFriction = 1.0f, g_aaRamp = 0.0f, g_aaCpr = 0.0f, g_aaLastYaw = 0.0f;
static LONG  g_aaLastCounts = 0;
static int   g_aaCprSamples = 0;
static void AimAssist(float& sx, float& sy, float dt)
{
    if (!g_aimAssist || dt <= 0) { g_aaFriction = 1.0f; g_aaRamp = 0; return; }
    float camPos[3], fwd[3];
    DWORD obj = 0; float dist = 0, tp[3] = {0, 0, 0};
    __try {
        volatile float* pos = (volatile float*)0x67AB6C; volatile float* rot = (volatile float*)0x67AB78;
        for (int i = 0; i < 3; ++i) { camPos[i] = pos[i]; fwd[i] = rot[6 + i]; }
        DWORD rec = *(volatile DWORD*)0x7CF804;
        int h = rec ? *(volatile int*)(rec + 0x56C) : -1;
        if (h != -1) obj = ((DWORD(__cdecl*)(int))0x4A9460)(h);
        if (obj) { for (int i = 0; i < 3; ++i) tp[i] = *(volatile float*)(obj + 0x1C + 4 * i); }
    } __except (1) { return; }
    // live calibration: counts sent last frame vs the yaw change it caused (only clear, steady turns)
    float yaw = atan2f(fwd[0], fwd[2]);
    float dyaw = yaw - g_aaLastYaw;
    if (dyaw > 3.14159f) dyaw -= 6.28318f; if (dyaw < -3.14159f) dyaw += 6.28318f;
    if (labs(g_aaLastCounts) >= 3 && fabsf(dyaw) > 0.002f && fabsf(dyaw) < 0.5f) {
        float c = (float)g_aaLastCounts / dyaw;               // signed counts per radian
        g_aaCpr = g_aaCprSamples ? g_aaCpr * 0.95f + c * 0.05f : c;
        if (++g_aaCprSamples == 60) Log("aim assist: calibrated %.0f mouse counts per radian", g_aaCpr);
    }
    g_aaLastYaw = yaw;
    // (c) turn ramp at full tilt
    float mag = sqrtf(g_rxLin * g_rxLin + g_ryLin * g_ryLin);
    g_aaRamp = mag > 0.99f ? fminf(g_aaRamp + dt, 0.4f) : 0.0f;
    float rampMax = g_aaFriction < 0.999f ? 1.67f : 3.25f;
    float ramp = 1.0f + (rampMax - 1.0f) * (g_aaRamp / 0.4f);
    if (!obj) {
        g_aaFriction = fminf(1.0f, g_aaFriction + 2.0f * dt);
        sx *= g_aaFriction * ramp; sy *= g_aaFriction * ramp;
        return;
    }
    float d[3] = { tp[0] - camPos[0], tp[1] - camPos[1], tp[2] - camPos[2] };
    dist = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    static DWORD lastObj = 0; static int tLogs = 0;
    if (obj != lastObj && tLogs < 15) { ++tLogs; Log("aim assist: target %08X at %.1f m (friction floor %.2f)", obj, dist, fmaxf(0.1f, fminf(0.9f, 0.9f - (dist - 1.0f) * 0.0571f))); }
    lastObj = obj;
    // on target = the target is within ~6 degrees of the view direction
    float dl = dist > 0.01f ? dist : 0.01f;
    float cosA = (d[0] * fwd[0] + d[1] * fwd[1] + d[2] * fwd[2]) / dl;
    bool onTarget = cosA > 0.9945f;
    // (a) friction
    float floorF = 0.9f - (dist - 1.0f) * 0.0571f; if (floorF < 0.1f) floorF = 0.1f; if (floorF > 0.9f) floorF = 0.9f;
    if (onTarget) g_aaFriction = fmaxf(floorF, g_aaFriction - 2.0f * dt);
    else          g_aaFriction = fminf(1.0f, g_aaFriction + 2.0f * dt);
    sx *= g_aaFriction * ramp; sy *= g_aaFriction * ramp;
    // (b) magnetism: gentle heading pull while the stick is (nearly) still, close targets only, within 12 degrees
    if (dist < 15.0f && fabsf(g_rxLin) < 0.25f && g_aaCprSamples >= 60 && fabsf(g_aaCpr) > 10.0f && cosA > 0.978f) {
        float tyaw = atan2f(d[0], d[2]);
        float err = tyaw - yaw; if (err > 3.14159f) err -= 6.28318f; if (err < -3.14159f) err += 6.28318f;
        float rate = 2.0f - (dist - 1.0f) / 7.0f; if (rate < 0) rate = 0;
        float turn = err * fminf(1.0f, rate * dt * 2.0f) * g_aimMagnet;   // fraction of the error per frame
        g_accX += turn * g_aaCpr;
    }
}
// v1.162 (user, Dec 7: Grand Nixon Island laggy from the level start, on the Deck and docked): frame-rate probe.
// Every 15 s in a level: frames, average fps, worst frame, slow frames, and how long OUR per-frame code (the mouse-poll
// hook below = input + gore / limit / blood ticks) took - plus the two settings that cost the most per frame
// (Shadow distance: real render-to-texture shadows up to N m, game 5).
static LARGE_INTEGER g_pfLast = {}, g_pfF = {};
static double g_pfSum = 0, g_pfMax = 0, g_pfOur = 0, g_pfOurMax = 0;
static int g_pfN = 0, g_pf33 = 0, g_pf50 = 0; static DWORD g_pfT0 = 0;
struct PfScope {
    LARGE_INTEGER t;
    PfScope() { QueryPerformanceCounter(&t); }
    ~PfScope() { LARGE_INTEGER e; QueryPerformanceCounter(&e); double us = (double)(e.QuadPart - t.QuadPart) * 1e6 / (double)g_pfF.QuadPart;
                 g_pfOur += us; if (us > g_pfOurMax) g_pfOurMax = us; }
};
// v1.166 (user, Dec 8: Grand Nixon much slower in Gaming Mode than in Desktop Mode, same settings): the perf lines also
// say what the Deck itself was doing. Under Proton the Linux files are visible as Z:\ - a background thread reads once a
// second: CPU clock (all cores, cpufreq), GPU clock (amdgpu pp_dpm_sclk '*' line), GPU busy %, APU power + its cap (TDP
// limit) and the APU temperature. On Windows these files do not exist -> nothing is read, nothing is logged.
// Once at start: Gaming Mode (gamescope) / Desktop Mode, the Proton tool and the Wine version.
static volatile LONG g_sysOn = 0;
static CRITICAL_SECTION g_sysCs;
static double g_sysCpu = 0, g_sysCpuLo = 0, g_sysGpu = 0, g_sysGpuLo = 0, g_sysBusy = 0, g_sysW = 0, g_sysTemp = 0, g_sysTempHi = 0;
static int g_sysN = 0; static double g_sysCap = 0;
static char g_sysGpuDir[MAX_PATH] = "", g_sysHwmon[MAX_PATH] = "";
static bool SysReadText(const char* path, char* buf, int cap)
{
    FILE* f = fopen(path, "rb"); if (!f) return false;
    size_t n = fread(buf, 1, cap - 1, f); fclose(f); buf[n] = 0; return n > 0;
}
static double SysReadNum(const char* path) { char b[64]; return SysReadText(path, b, sizeof(b)) ? atof(b) : -1; }
static DWORD WINAPI SysProbe(LPVOID)
{
    char p[MAX_PATH], b[512];
    for (;;) {
        double cpu = 0; int nc = 0;
        for (int i = 0; i < 16; ++i) {
            snprintf(p, sizeof(p), "Z:\\sys\\devices\\system\\cpu\\cpu%d\\cpufreq\\scaling_cur_freq", i);
            double v = SysReadNum(p); if (v <= 0) break; cpu += v; ++nc;
        }
        double gpu = -1, busy = -1, w = -1, temp = -1, capw = -1;
        if (g_sysGpuDir[0]) {
            snprintf(p, sizeof(p), "%s\\pp_dpm_sclk", g_sysGpuDir);
            if (SysReadText(p, b, sizeof(b)))
                for (char* l = b; l && *l; ) {                     // "1: 1600Mhz *"
                    char* e = strchr(l, '\n'); if (e) *e = 0;
                    if (strchr(l, '*')) { const char* c = strchr(l, ':'); if (c) gpu = atof(c + 1); }
                    l = e ? e + 1 : nullptr;
                }
            snprintf(p, sizeof(p), "%s\\gpu_busy_percent", g_sysGpuDir); busy = SysReadNum(p);
        }
        if (g_sysHwmon[0]) {
            snprintf(p, sizeof(p), "%s\\power1_average", g_sysHwmon); w = SysReadNum(p);
            if (w <= 0) { snprintf(p, sizeof(p), "%s\\power1_input", g_sysHwmon); w = SysReadNum(p); }
            snprintf(p, sizeof(p), "%s\\power1_cap", g_sysHwmon); capw = SysReadNum(p);
            snprintf(p, sizeof(p), "%s\\temp1_input", g_sysHwmon); temp = SysReadNum(p);
        }
        EnterCriticalSection(&g_sysCs);
        if (nc) { double c = cpu / nc / 1e6; g_sysCpu += c; if (!g_sysN || c < g_sysCpuLo) g_sysCpuLo = c; }
        if (gpu > 0) { g_sysGpu += gpu; if (!g_sysN || gpu < g_sysGpuLo) g_sysGpuLo = gpu; }
        if (busy >= 0) g_sysBusy += busy;
        if (w > 0) g_sysW += w / 1e6;
        if (capw > 0) g_sysCap = capw / 1e6;
        if (temp > 0) { g_sysTemp += temp / 1000; if (temp / 1000 > g_sysTempHi) g_sysTempHi = temp / 1000; }
        ++g_sysN;
        LeaveCriticalSection(&g_sysCs);
        Sleep(1000);
    }
}
// v1.169: which Direct3D 8 really runs (research item 6). Game-folder d3d8.dll = a wrapper / proxy; it may load the
// system d3d8, which under Proton is Wine's WineD3D unless PROTON_DXVK_D3D8=1 (then DXVK). Laptop Dec 8: DXVK 3.1.1's
// d3d8 + d3d9 in the game folder ran the mod fine.
static bool ModHasText(HMODULE m, const char* txt)
{
    if (!m) return false;
    auto dos = (IMAGE_DOS_HEADER*)m; auto nt = (IMAGE_NT_HEADERS*)((BYTE*)m + dos->e_lfanew);
    const BYTE* b = (const BYTE*)m; size_t n = nt->OptionalHeader.SizeOfImage, L = strlen(txt);
    __try {
        for (size_t i = 0; i + L < n; i += 0x1000) {   // page by page: skip what is not readable
            MEMORY_BASIC_INFORMATION mi; if (!VirtualQuery(b + i, &mi, sizeof(mi)) || mi.State != MEM_COMMIT || (mi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) continue;
            size_t end = i + 0x1000 + L < n ? i + 0x1000 + L : n;
            for (size_t j = i; j + L <= end; ++j) if (b[j] == (BYTE)txt[0] && !memcmp(b + j, txt, L)) return true;
        }
    } __except (1) {}
    return false;
}
static void D3DModulesLog()
{
    static bool done = false; if (done) return; done = true;
    char p8[MAX_PATH] = "", p9[MAX_PATH] = "";
    HMODULE m8 = GetModuleHandleA("d3d8.dll"), m9 = GetModuleHandleA("d3d9.dll");
    if (m8) GetModuleFileNameA(m8, p8, sizeof(p8));
    if (m9) GetModuleFileNameA(m9, p9, sizeof(p9));
    bool wined3d = GetModuleHandleA("wined3d.dll") != nullptr;
    bool dxvk = ModHasText(m9, "DXVK") || ModHasText(m8, "DXVK") || ModHasText(m9, "dxvk") || ModHasText(m8, "dxvk");
    // a proxy d3d8 loads the real one under the same name from the system folder - list every d3d8 / d3d9 module
    char extra[600] = ""; HANDLE sn = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, GetCurrentProcessId());
    if (sn != INVALID_HANDLE_VALUE) {
        MODULEENTRY32W me = {}; me.dwSize = sizeof(me);
        for (BOOL ok = Module32FirstW(sn, &me); ok; ok = Module32NextW(sn, &me)) {
            char mod[256], path[MAX_PATH];
            WideCharToMultiByte(CP_ACP, 0, me.szModule, -1, mod, sizeof(mod), nullptr, nullptr);
            WideCharToMultiByte(CP_ACP, 0, me.szExePath, -1, path, sizeof(path), nullptr, nullptr);
            if (_stricmp(mod, "d3d8.dll") && _stricmp(mod, "d3d9.dll") && _stricmp(mod, "wined3d.dll")) continue;
            if (!_stricmp(path, p8) || !_stricmp(path, p9)) continue;
            if (ModHasText(me.hModule, "DXVK") || ModHasText(me.hModule, "dxvk")) dxvk = true;
            size_t l = strlen(extra); snprintf(extra + l, sizeof(extra) - l, "%s%s", l ? ", " : "", path);
        }
        CloseHandle(sn);
    }
    Log("renderer: %s - d3d8 %s%s%s%s%s", dxvk ? "DXVK (Vulkan)" : wined3d ? "WineD3D (Wine's own, slower)" : "Windows Direct3D",
        p8[0] ? p8 : "not loaded", p9[0] ? ", d3d9 " : "", p9, extra[0] ? "; also loaded: " : "", extra);
}
static void SysProbeStart()
{
    D3DModulesLog();   // v1.169
    static bool tried = false; if (tried) return; tried = true;
    if (GetFileAttributesA("Z:\\sys\\devices\\system\\cpu") == INVALID_FILE_ATTRIBUTES) return;   // not Linux / Proton
    char p[MAX_PATH];
    for (int i = 0; i < 4 && !g_sysGpuDir[0]; ++i) {
        snprintf(p, sizeof(p), "Z:\\sys\\class\\drm\\card%d\\device\\pp_dpm_sclk", i);
        if (GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES) snprintf(g_sysGpuDir, sizeof(g_sysGpuDir), "Z:\\sys\\class\\drm\\card%d\\device", i);
    }
    if (g_sysGpuDir[0]) {
        WIN32_FIND_DATAA fd; snprintf(p, sizeof(p), "%s\\hwmon\\hwmon*", g_sysGpuDir);
        HANDLE h = FindFirstFileA(p, &fd);
        if (h != INVALID_HANDLE_VALUE) { snprintf(g_sysHwmon, sizeof(g_sysHwmon), "%s\\hwmon\\%s", g_sysGpuDir, fd.cFileName); FindClose(h); }
    }
    char gs[8] = "", de[64] = "", tool[1024] = "";
    bool gamescope = GetEnvironmentVariableA("GAMESCOPE_WAYLAND_DISPLAY", gs, sizeof(gs)) > 0;
    GetEnvironmentVariableA("XDG_CURRENT_DESKTOP", de, sizeof(de));
    GetEnvironmentVariableA("STEAM_COMPAT_TOOL_PATHS", tool, sizeof(tool));
    if (char* c = strchr(tool, ':')) *c = 0;
    const char* tn = tool; for (const char* s = tool; *s; ++s) if (*s == '/' || *s == '\\') tn = s + 1;
    const char* wv = "?";
    if (HMODULE nt = GetModuleHandleA("ntdll.dll"))
        if (auto f = (const char* (__cdecl*)())GetProcAddress(nt, "wine_get_version")) wv = f();
    Log("system: Linux / Proton - %s%s%s, Proton tool '%s', Wine %s; GPU %s; clocks / power read once a second for the perf lines",
        gamescope ? "Gaming Mode (gamescope)" : "Desktop Mode", de[0] ? " / desktop " : "", de, tn[0] ? tn : "?", wv,
        g_sysGpuDir[0] ? g_sysGpuDir : "not found");
    InitializeCriticalSection(&g_sysCs);
    InterlockedExchange(&g_sysOn, 1);
    CreateThread(nullptr, 0, SysProbe, nullptr, 0, nullptr);
}
// "; Deck: CPU 2.8 GHz (low 1.4), GPU 1600 MHz (low 400), GPU busy 85 %, APU 12.1 W (limit 15 W), 70 C (max 74)"
static void SysProbeText(char* out, int cap)
{
    out[0] = 0;
    if (!g_sysOn) return;
    EnterCriticalSection(&g_sysCs);
    int n = g_sysN;
    if (n) {
        int k = snprintf(out, cap, "; Deck: CPU %.2f GHz (low %.2f)", g_sysCpu / n, g_sysCpuLo);
        if (g_sysGpu > 0 && k < cap) k += snprintf(out + k, cap - k, ", GPU %.0f MHz (low %.0f), GPU busy %.0f %%", g_sysGpu / n, g_sysGpuLo, g_sysBusy / n);
        if (g_sysW > 0 && k < cap) k += snprintf(out + k, cap - k, ", APU %.1f W (limit %.0f W)", g_sysW / n, g_sysCap);
        if (g_sysTemp > 0 && k < cap) k += snprintf(out + k, cap - k, ", %.0f C (max %.0f)", g_sysTemp / n, g_sysTempHi);
    }
    g_sysCpu = g_sysCpuLo = g_sysGpu = g_sysGpuLo = g_sysBusy = g_sysW = g_sysTemp = g_sysTempHi = 0; g_sysN = 0;
    LeaveCriticalSection(&g_sysCs);
}
static void PerfFrame()
{
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    if (!g_pfF.QuadPart) QueryPerformanceFrequency(&g_pfF);
    if (g_pfLast.QuadPart) {
        double ms = (double)(t.QuadPart - g_pfLast.QuadPart) * 1000.0 / (double)g_pfF.QuadPart;
        // v1.169: with the 30 fps frame cap every frame is ~33.3 ms, so "slow" starts at 40 ms there (laptop: half the frames counted)
        double slow = g_frameCap == 4 ? 40.0 : 33.4;
        if (ms < 500) { g_pfSum += ms; ++g_pfN; if (ms > g_pfMax) g_pfMax = ms; if (ms > slow) ++g_pf33; if (ms > 50) ++g_pf50; }
    }
    g_pfLast = t;
    DWORD now = GetTickCount();
    if (!g_pfT0) g_pfT0 = now;
    if (now - g_pfT0 < 15000) return;
    bool inLevel = *(volatile DWORD*)0x6B70FC != 0;
    SysProbeStart();                                      // v1.166
    char sys[256]; SysProbeText(sys, sizeof(sys));
    RECT rc = {}; HWND w = GetActiveWindow(); if (w) GetClientRect(w, &rc);
    char cap[16];
    if (g_frameCap > 0 && g_frameCap <= 4) snprintf(cap, sizeof(cap), "%d fps", kFrameCapFps[g_frameCap]); else snprintf(cap, sizeof(cap), "off");
    if (g_pfN > 30 && inLevel)
        Log("perf: %d frames in %lu s - average %.1f fps (%.1f ms), worst %.0f ms, %d frames over %d ms, %d over 50 ms; "
            "our per-frame code %.2f ms average (worst %.1f ms); shadow distance %d m, frame cap %s; window %ldx%ld (screen %dx%d)%s",
            g_pfN, (now - g_pfT0) / 1000, 1000.0 * g_pfN / g_pfSum, g_pfSum / g_pfN, g_pfMax, g_pf33, g_frameCap == 4 ? 40 : 33, g_pf50,
            g_pfOur / g_pfN / 1000.0, g_pfOurMax / 1000.0, g_shadowDist, cap, rc.right, rc.bottom,
            GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), sys);
    g_pfT0 = now; g_pfSum = g_pfMax = g_pfOur = g_pfOurMax = 0; g_pfN = g_pf33 = g_pf50 = 0;
}
static HRESULT WINAPI Hook_GetDeviceState(void* self, DWORD size, LPVOID data)
{
    HRESULT hr = o_GetDeviceState(self, size, data);
    if (self != g_mouse || FAILED(hr) || !data || size < 16) return hr;
    PerfFrame();                                          // v1.162
    PfScope pfScope;
    {   // v1.151: the Extended menu takes the mouse (movement, wheel, left / right button presses)
        static bool lWas = false, rWas = false;
        LONG* mm = (LONG*)data; BYTE* bb = (BYTE*)data + 12;
        bool l = (bb[0] & 0x80) != 0, r = (bb[1] & 0x80) != 0;
        if (g_enhOpen && g_menuMouse) {
            InterlockedExchangeAdd(&g_mcDx, mm[0]); InterlockedExchangeAdd(&g_mcDy, mm[1]); InterlockedExchangeAdd(&g_mcWheel, mm[2]);
            if (l && !lWas) InterlockedIncrement(&g_mcLeft);
            if (r && !rWas) InterlockedIncrement(&g_mcRight);
            mm[0] = mm[1] = mm[2] = 0;
        }
        lWas = l; rWas = r;
    }
    if (g_photo && !PhotoHeld()) {                        // v1.21: the photo camera takes the mouse
        int* mm = (int*)data; g_phMx += mm[0]; g_phMy += mm[1]; g_phMw += mm[2];
        mm[0] = mm[1] = mm[2] = 0; memset((BYTE*)data + 12, 0, size - 12 > 8 ? 8 : size - 12);
    }
    ++g_frameNo;
    PadUpdate();
    SendKeys();

    LARGE_INTEGER now; QueryPerformanceCounter(&now);
    float dt = (float)(now.QuadPart - g_lastUpdate.QuadPart) / (float)g_qpf.QuadPart;
    g_lastUpdate = now;
    if (dt > 0.1f) dt = 0.1f;               // after pauses / loading

    float ry = g_cfg.invertY ? -g_ry : g_ry;
    // during interrogations the game reads mouse movement as "force" - the stick needs much more range
    bool interrogating = *(volatile DWORD*)kCurrentInterrogation != 0;
    if (interrogating != g_wasInterrogating) {
        DWORD g = *(volatile DWORD*)kCurrentInterrogation;
        Log("interrogation %s%s", interrogating ? "started" : "ended",
            interrogating ? ((*(volatile BYTE*)(g + 0xCC) & 0x2) ? " (standard)" : " (environment)") : "");
        g_wasInterrogating = interrogating;
        if (interrogating) g_placeStart = GetTickCount(), g_placeStep = 0;
        if (interrogating) NearObjectScan();                          // v1.99d diag (wood chipper entity / bones)
    }
    if (g_devLogBones && interrogating && g_placeStep < 4 && GetTickCount() - g_placeStart > (DWORD)(1000 + 2000 * g_placeStep)) {
        char why[32]; snprintf(why, sizeof(why), "%.0f s into the interrogation", (GetTickCount() - g_placeStart) / 1000.0);
        LogPairPlacement(why); ++g_placeStep;
    }
    // group+0xCC bit 0x2 = "+Permanent" = one of the 4 standard interrogations that work anywhere
    DWORD grp = *(volatile DWORD*)kCurrentInterrogation;
    ApplyHelpKey();
    ApplyHolsterKey();
    UpdateFooterLabels();
    UpdateHitRumble();
    UpdateQuickKillRumble();
    GorePendingUpdate();   // v0.46.3
    UpdateEnvKillPulses();
    NooseBloodTick(interrogating);                          // v1.131
    NooseAnimTick(interrogating);                           // v1.138
    if (InterrogationShieldMode()) interrogating = false;   // (called every frame so its log state stays right)   // v0.11: shield after the interrogation = normal camera
    bool standard = interrogating && (*(volatile BYTE*)(grp + 0xCC) & 0x2);
    float boost = !interrogating ? 1.0f : (standard ? g_cfg.interrogationBoost : g_cfg.envInterrogationBoost);
    float sx = g_rx, sy = ry;
    if (!interrogating && !g_photo) AimAssist(sx, sy, dt);   // v0.52: console aim assist (off by default)
    if (interrogating) {           // own curve: a gentle push must give a gentle force (slow push into the chipper)
        float lm = sqrtf(g_rxLin * g_rxLin + g_ryLin * g_ryLin);
        float cm = lm > 0 ? powf(lm, g_cfg.interrogationCurve) / lm : 0;
        sx = g_rxLin * cm; sy = (g_cfg.invertY ? -g_ryLin : g_ryLin) * cm;
    }
    if (interrogating && g_cfg.interrogationNativeStick) { sx = 0; sy = 0; }   // the game reads the stick itself
    if (interrogating && g_cfg.consoleStick && g_pad) { sx = 0; sy = 0; }      // v0.28: the stick goes in at 0x4D270D instead
    g_accX += sx * g_cfg.lookSensX * g_cfg.lookScale * boost * dt;   // v0.29: LookSensitivity multiplier
    g_accY += sy * g_cfg.lookSensY * g_cfg.lookScale * boost * dt;
    LONG ix = (LONG)g_accX, iy = (LONG)g_accY;
    g_aaLastCounts = (!interrogating && !g_photo) ? ix : 0;   // v0.52: aim assist calibration
    g_accX -= ix; g_accY -= iy;

    LONG* m = (LONG*)data;                  // DIMOUSESTATE / DIMOUSESTATE2: lX, lY, lZ, then buttons
    if (interrogating && g_cfg.logInterrogation) {
        static DWORD t0 = 0; static int frames = 0; static LONG mx = 0, my = 0, px = 0, py = 0, sxs = 0, sys = 0;
        frames++; mx += labs(m[0]); my += labs(m[1]); sxs += labs(ix); sys += labs(iy);
        if (labs(m[1]) > py) py = labs(m[1]); if (labs(m[0]) > px) px = labs(m[0]);
        if (GetTickCount() - t0 > 500) {
            if (mx || my || sxs || sys)
                Log("interrogation input / frame: trackpad-mouse x %.1f y %.1f (peak %ld %ld) | stick x %.1f y %.1f",
                    (float)mx / frames, (float)my / frames, px, py, (float)sxs / frames, (float)sys / frames);
            t0 = GetTickCount(); frames = 0; mx = my = px = py = sxs = sys = 0;
        }
    }
    m[0] += ix; m[1] += iy;
    BYTE* buttons = (BYTE*)data + 12;
    int nButtons = (int)size - 12;
    if (g_enhOpen && nButtons > 0) memset(buttons, 0, nButtons > 8 ? 8 : nButtons);   // v1.13: no real clicks under the menu
    for (int i = 0; i < P_COUNT; ++i) {
        const Target& t = g_cfg.map[i];
        if (t.kind == T_MOUSE_BUTTON && g_down[i] && t.value < nButtons) buttons[t.value] |= 0x80;
        if (t.kind == T_WHEEL) { if (g_down[i] && !g_wheelPrev[i]) m[2] += t.value; g_wheelPrev[i] = g_down[i]; }
    }
    return hr;
}

static HRESULT WINAPI Hook_GetDeviceData(void* self, DWORD cb, LPVOID rgdod, LPDWORD inout, DWORD flags)
{
    DWORD cap = inout ? *inout : 0;
    HRESULT hr = o_GetDeviceData(self, cb, rgdod, inout, flags);
    if (self != g_mouse || FAILED(hr) || !rgdod || !inout || (flags & 1 /*DIGDD_PEEK*/) || cb < 16) return hr;

    DWORD n = *inout;
    auto push = [&](DWORD ofs, DWORD value) {
        if (n >= cap) return;
        BYTE* p = (BYTE*)rgdod + n * cb;
        memset(p, 0, cb);
        DWORD* d = (DWORD*)p;
        d[0] = ofs; d[1] = value; d[2] = GetTickCount(); d[3] = ++g_seq;
        ++n;
    };
    if (g_photo && !PhotoHeld()) {                    // v1.21: photo mode - no mouse events for the game
        DWORD keep = 0;
        for (DWORD i = 0; i < n; ++i) {
            BYTE* e = (BYTE*)rgdod + i * cb; DWORD ofs = *(DWORD*)e;
            if (ofs < 12 || (*(DWORD*)(e + 4) & 0x80)) continue;   // movement / wheel / presses dropped, releases pass
            if (keep != i) memmove((BYTE*)rgdod + keep * cb, e, cb);
            ++keep;
        }
        n = keep;
    }
    if (g_enhOpen) {                                  // v1.13: real mouse clicks do not reach the pause screen under the menu
        DWORD keep = 0;
        for (DWORD i = 0; i < n; ++i) {
            BYTE* e = (BYTE*)rgdod + i * cb; DWORD ofs = *(DWORD*)e;
            if (ofs >= 12 && ofs < 20 && (*(DWORD*)(e + 4) & 0x80)) continue;   // button press (releases pass)
            if (keep != i) memmove((BYTE*)rgdod + keep * cb, e, cb);
            ++keep;
        }
        n = keep;
    }
    // press/release events for pad buttons mapped to mouse buttons (DIMOFS_BUTTON0 = 12)
    PadUpdate();
    for (int i = 0; i < P_COUNT; ++i) {
        const Target& t = g_cfg.map[i];
        if (t.kind == T_MOUSE_BUTTON && g_down[i] != g_mouseSent[i] && n < cap) {
            push(12 + t.value, g_down[i] ? 0x80 : 0);
            g_mouseSent[i] = g_down[i];
        }
    }
    *inout = n;
    return hr;
}

static HRESULT WINAPI Hook_CreateDevice(void* self, REFGUID guid, void** dev, void* outer)
{
    HRESULT hr = o_CreateDevice(self, guid, dev, outer);
    if (SUCCEEDED(hr) && dev && *dev && IsEqualGUID(guid, kGUID_SysMouse)) {
        g_mouse = *dev;
        void** vt = *(void***)g_mouse;
        if (vt[9] != (void*)Hook_GetDeviceState)  PatchPointer(&vt[9],  (void*)Hook_GetDeviceState, (void**)&o_GetDeviceState);
        if (vt[10] != (void*)Hook_GetDeviceData)  PatchPointer(&vt[10], (void*)Hook_GetDeviceData,  (void**)&o_GetDeviceData);
        Log("mouse device hooked");
    }
    return hr;
}

static HRESULT WINAPI Hook_DI8Create(HINSTANCE inst, DWORD ver, REFIID iid, LPVOID* out, void* outer)
{
    HRESULT hr = o_DI8Create(inst, ver, iid, out, outer);
    if (SUCCEEDED(hr) && out && *out) {
        void** vt = **(void****)out;
        if (vt[3] != (void*)Hook_CreateDevice) PatchPointer(&vt[3], (void*)Hook_CreateDevice, (void**)&o_CreateDevice);
        Log("DirectInput hooked");
    }
    return hr;
}


// ---------------------------------------------------------------- v0.4 diagnostics: quick-kill blood decal
// Three call sites in the quick-kill code (function around 0x4CCCB0) are redirected through logging
// wrappers that call the original functions unchanged, so gameplay is not affected.
static void PatchCall(DWORD site, void* hook, DWORD expectedTarget)
{
    BYTE* p = (BYTE*)site;
    DWORD target = site + 5 + *(LONG*)(p + 1);
    if (p[0] != 0xE8 || target != expectedTarget) { Log("call at %08X not as expected - skipped", site); return; }
    DWORD old; VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old);
    *(LONG*)(p + 1) = (LONG)((DWORD)hook - (site + 5));
    VirtualProtect(p, 5, old, &old);
    Log("hooked call at %08X", site);
}
// ---------------------------------------------------------------- v0.51: windowed mode + slaughter flashback whispers
// Found by comparing the PC demo 1.00 exe (2004-11-30) with retail (notes\CUT_CONTENT_CATALOG.md section 29).
// WINDOWED: 1.00 read a registry value "Windowed"; retail calls the D3D setup 0x511C80(w, h, fullscreen) with a
//   constant fullscreen = 1 (push 1 at 0x4DD761 = 6A 01). The flag goes to 0x913258; the present setup 0x516CC7
//   still turns it into D3D "Windowed". [Display] Windowed=1 -> the push becomes 0. Read at start (restart to apply).
// WHISPERS: slaughter start 0x4B85A0 looks up the foley "SL <level>" (0x461040 at 0x4B8705) and keeps the id in
//   0x666F88; during slaughter a 8-11 s timer plays it at the player (0x4BB385, English / language 2 only). No table
//   has any "SL <level>" -> id -1 -> nothing plays. 1.00 fell back to "SL FLASHBACK" (foley.tbl: SFX_SL_FLSHBCK_1-6,
//   in retail audio.vpp). [Beta] FlashbackWhispers=1 restores that fallback (checked at each slaughter start).
static int g_windowed = 0, g_whispers = 0;
static int g_whisperLogs = 0;
static int __cdecl Hook_SlaughterFoley(const char* name)
{
    typedef int(__cdecl* Foley_t)(const char*);
    int id = ((Foley_t)0x461040)(name);
    if (id == -1 && g_whispers) {
        id = ((Foley_t)0x461040)("SL FLASHBACK");
        if (g_whisperLogs++ < 10) Log("slaughter: '%s' has no sound -> flashback whispers (foley id %d)", name ? name : "?", id);
    }
    return id;
}
// v1.116: Slaughter background music for the Apartment and Pier 74 Revisited levels. Slaughter start (0x4C16BC) builds
//   "SL_BG_%s_%d" from the level file name minus its last character (Apart1 / ApartA -> "Apart", harb2nd1 -> "harb2nd")
//   but the files in audio.vpp are SL_BG_APRT_1-3 and SL_BG_HAR2ND_1-3 -> those two levels never got Slaughter music
//   (every build). Always on (bug fix, v1.117): maps the two names; every other level is passed through unchanged.
static int g_slMusicFix = 1;
static int g_slMusicLogs = 0;
static int __cdecl Hook_SlaughterMusicName(char* buf, const char* fmt, const char* lvl, int n)
{
    const char* use = lvl;
    if (g_slMusicFix && lvl) {
        if (!_stricmp(lvl, "Apart")) use = "APRT";
        else if (!_stricmp(lvl, "harb2nd")) use = "HAR2ND";
    }
    int r = sprintf(buf, fmt, use, n);
    if (g_slMusicLogs++ < 20) {
        if (use != lvl) Log("slaughter music: %s (name fixed; the game asked for the missing SL_BG_%s_%d)", buf, lvl, n);
        else Log("slaughter music: %s", buf);
    }
    return r;
}
static void InstallWindowedAndWhispers(const char* ini)
{
    g_windowed = GetPrivateProfileIntA("Display", "Windowed", 0, ini) ? 1 : 0;
    // v1.115: the whispers belong to the cut 2004 PISTOL Slaughter mode (user, Nov 29: they match its music), so the
    // retail knife mode no longer gets them and the menu row is gone. The hook stays for the pistol-mode rework.
    g_whispers = 0;
    g_aimAssist = GetPrivateProfileIntA("Settings", "AimAssist", 0, ini) ? 1 : 0;              // v0.52
    { char v[32]; GetPrivateProfileStringA("Settings", "AimMagnetStrength", "1.0", v, sizeof(v), ini); g_aimMagnet = (float)atof(v);
      if (g_aimMagnet < 0) g_aimMagnet = 0; if (g_aimMagnet > 3) g_aimMagnet = 3; }
    PatchCall(0x4B8705, (void*)Hook_SlaughterFoley, 0x461040);   // always hooked; does nothing while the option is off
    PatchCall(0x4C16BC, (void*)Hook_SlaughterMusicName, 0x5DAADD);   // sprintf of "SL_BG_%s_%d"
    if (g_windowed) {
        BYTE* p = (BYTE*)0x4DD761;
        if (p[0] == 0x6A && p[1] == 0x01) {
            DWORD old; VirtualProtect(p, 2, PAGE_EXECUTE_READWRITE, &old);
            p[1] = 0x00;
            VirtualProtect(p, 2, old, &old);
            Log("display: windowed mode on (fullscreen argument at 004DD762 = 0)");
        } else Log("display: windowed mode - code at 004DD761 not as expected (%02X %02X) - skipped", p[0], p[1]);
    }
}
static int g_diagCount = 0;
static int g_decalLayers = 2;     // [Settings] DecalLayers: 1 = normal, 2-4 = bloodier
static bool g_decalDiag = true;   // [Settings] DecalDiagnostics
static bool DiagOk() { return g_diagCount++ < 200; }
static DWORD CurQK() { return *(volatile DWORD*)0x7D1130; }

// 0x4CD62C: "did the grab-finish trigger fire?"  (0x4191D0(entity, trigger, -1) -> al)
typedef char (__cdecl* TrigCheck_t)(DWORD, DWORD, DWORD);
static char __cdecl Diag_GrabFinish(DWORD ent, DWORD trig, DWORD idx)
{
    char r = ((TrigCheck_t)0x4191D0)(ent, trig, idx);
    if (r && g_decalDiag && DiagOk()) {
        DWORD qk = CurQK();
        if (qk) Log("decal-diag: grab-finish fired, quick kill record %08X flags %08X size %.3f pos %.3f %.3f %.3f",
                    qk, *(DWORD*)(qk + 0x7C), *(float*)(qk + 0x24), *(float*)(qk + 4), *(float*)(qk + 8), *(float*)(qk + 0xC));
        else    Log("decal-diag: grab-finish fired, but no quick kill record is active");
    }
    return r;
}
// 0x4CDA26: gate before the decal (0x462170 must return non-zero)
static int __cdecl Diag_Gate()
{
    int r = ((int (__cdecl*)())0x462170)();
    if (g_decalDiag && DiagOk()) Log("decal-diag: gate 0x462170 returned %d (0 = decal skipped)", r);
    return r;
}
// 0x4CDAFB: the decal paint call itself (0x52F820, 6 arguments)
typedef int (__cdecl* Paint_t)(DWORD, DWORD, DWORD, DWORD, DWORD, DWORD);
static int __cdecl Diag_Paint(DWORD a, DWORD b, DWORD c, DWORD d, DWORD e, DWORD f)
{
    int r = ((Paint_t)0x52F820)(a, b, c, d, e, f);
    // bloodier: paint the same decal again on top (each extra layer makes the stain denser)
    for (int i = 1; i < g_decalLayers; ++i) ((Paint_t)0x52F820)(a, b, c, d, e, f);
    if (g_decalDiag && DiagOk()) { float len; memcpy(&len, &e, 4);
        Log("decal-diag: PAINT called (texture %08X mesh %08X length %.3f) -> returned %d", a, b, len, r); }
    return r;
}
static void InstallDecalDiag()
{
    PatchCall(0x4CD62C, (void*)Diag_GrabFinish, 0x4191D0);
    PatchCall(0x4CDA26, (void*)Diag_Gate,       0x462170);
    PatchCall(0x4CDAFB, (void*)Diag_Paint,      0x52F820);
}

// ---------------------------------------------------------------- v0.44: gore options ([Gore], menu page "Gore")
// G1 Exploding heads (Off / Random 50-50 / Always), G4a Blood on clothes (chest + upper back after a head gib),
// G4b Bullet hit blood (Normal / Bigger / Heavy). Defaults = the behaviour before v0.44 (Always / Off / Normal).
// Facts (pun.exe, checked in Ghidra / capstone, see cut_content\scans\overnight2\gore_batch1.md):
//  * Gibs (0x411870, esi = CORPSE) exist only on corpses. A head gib from an animation "gib-head" trigger is applied
//    a) at corpse creation (0x413C50: trigger already passed in the death anim -> entity +0xB04 bit 0x40000 ->
//       gib at 0x415203) and b) in the corpse update (0x411E50: trigger fires on the corpse anim -> gib at 0x41201A).
//  * Both places hold the retail "no head gib while a quick kill plays" check (9 bytes at 0x414F38 / 0x411F9C:
//    mov eax,[0x7D112C]; test eax,eax; jne apply  (EB = always apply on the gore-patched exe), then the player state
//    [0x6B70FC]+0x860 == 4 / 8 -> skip unless the player flag [0x7CF804]+0x1F3 is set).
//  * We replace those 11 bytes with  call stub; test al,al; jne apply; jmp skip  -> our function decides.
//  * Body decal paint 0x52F820(texture, mesh, pos*, dir*, float half-size, flag): pos / dir in the mesh's own space
//    (y up, +z = front). flag 1 = bind pose + a depth clip of +-size along dir (quick-kill decals);
//    flag 0 = current pose, no depth clip (gunfire blood_hit01 mark at 0x41F4C1). Decal records: 256 (free list
//    0xC93610, next +0x18); vertex arena used 0xC93638, limit = imm at 0x52EA25 (4 MB on the patched exe).
static int g_goreHeads   = 2;   // [Gore] ExplodingHeads   0 Off, 1 Random 50-50, 2 Always (gore-patched exe)
static int g_goreClothes = 0;   // [Gore] BloodOnClothes   1 = chest / shoulder + upper back splats after a head gib
static int g_goreBullet  = 0;   // [Gore] BulletHitBlood   0 Normal, 1 Bigger, 2 Heavy
static int g_goreLogCount = 0;
static bool GoreLogOk() { return g_goreLogCount++ < 300; }

static DWORD ArenaLimit() { DWORD v = *(DWORD*)0x52EA25; return (v >= 0x8000 && v <= 0x10000000) ? v : 0x19000; }
static DWORD ArenaUsed()  { return *(volatile DWORD*)0xC93638; }
static int FreeDecalRecords()
{
    __try {
        DWORD h = *(volatile DWORD*)0xC93610; if (!h) return 0;
        int n = 1; DWORD p = *(volatile DWORD*)(h + 0x18);
        while (p && p != h && n < 1200) { ++n; p = *(volatile DWORD*)(p + 0x18); }
        return n;
    } __except (1) { return 0; }
}
// room for extra decals: arena below `share` of its size and at least `records` free decal records
static bool DecalRoom(float share, int records)
{
    __try { return *(BYTE*)0x52EA24 == 0x3D && ArenaUsed() < (DWORD)(ArenaLimit() * share) && FreeDecalRecords() >= records; }
    __except (1) { return false; }
}
static DWORD ShotTex()  { return *(volatile DWORD*)(0x6D8708 + (rand() % 3) * 4); }   // shot_01/02/03_64.tga
static DWORD HitTex()   { return *(volatile DWORD*)0x61F1B8; }                         // blood_hit01.tga
static float Jit(float a) { return ((rand() % 2001) - 1000) / 1000.0f * a; }
// one decal in the mesh's own space; returns true if something was painted (the arena grew)
static bool PaintLocal(DWORD tex, DWORD mesh, float x, float y, float z, float dx, float dy, float dz, float size, int flag)
{
    if (!tex || !mesh || size <= 0) return false;
    float p[3] = { x, y, z }, d[3] = { dx, dy, dz };
    DWORD s; memcpy(&s, &size, 4);
    DWORD before = ArenaUsed();
    __try { ((Paint_t)0x52F820)(tex, mesh, (DWORD)p, (DWORD)d, s, (DWORD)flag); }
    __except (1) { Log("gore: decal paint raised an exception (mesh %08X) - skipped", mesh); return false; }
    return ArenaUsed() != before;
}
static DWORD CorpseMesh(DWORD corpse) { __try { return corpse ? *(volatile DWORD*)(corpse + 0x94) : 0; } __except (1) { return 0; } }

// v0.45: which kill is it? The corpse plays the victim's death anim: index at corpse +0x254 into the anim slot table
// 0xC9C988 (0x24 bytes per slot, 0xC80 slots, name string at +0; see 0x530C10 / 0x531A0B).
static int g_goreVary = 1;      // [Gore] WoundVariation  1 = wound spots shift a little per kill
static bool CorpseAnimName(DWORD corpse, char* out, size_t n)
{
    out[0] = 0;
    __try {
        int idx = *(volatile int*)(corpse + 0x254);
        if (idx < 0 || idx >= 0xC80) return false;
        const char* s = (const char*)(0xC9C988 + idx * 0x24);
        size_t i = 0;
        for (; i + 1 < n && i < 0x19 && s[i]; ++i) out[i] = (char)tolower((unsigned char)s[i]);
        out[i] = 0;
        return i > 0;
    } __except (1) { out[0] = 0; return false; }
}
// Slaughter-mode kills (punch head, uppercut, dive bash) always gib as in the retail game; v0.46: so do the two
// non-gun head gibs (flamethrower in the mouth, grenade in the mouth)
static bool IsSlaughterAnim(const char* a)
{
    return strstr(a, "male_sm_") || strstr(a, "male_qk_flame_mouf") || strstr(a, "male_qk_grenade");
}
// v0.46: the game's 12 always-loaded spatter textures [0x6D8708 + i*4]: 0-2 shot_01/02/03 round, 3 shot_05 DRIP,
// 4 shot_06 ring, 5 shot_07 drops, 6 shot_14 DENSE, 7 shot_15, 8 shot_16, 9 shot_31 SMEAR (64x128),
// 10 shot_35 SPRAY streak, 11 shot_36 splash
enum { TX_DRIP = 3, TX_DENSE = 6, TX_SMEAR = 9, TX_STREAK = 10, TX_SPLASH = 11, TX_HIT = 100, TX_RND = 101 };
static DWORD SpatTex(int i)
{
    if (i == TX_HIT) return HitTex();
    if (i == TX_RND || i < 0 || i > 11) return ShotTex();
    return *(volatile DWORD*)(0x6D8708 + i * 4);
}
// v0.46: a small blood burst attached to the corpse's neck point (same attach as the game's own gib burst):
// effect id 0x40E440(name); spawn 0x40E5C0(id, room, pos*, orient*, 0, parent handle, point, parent handle)
static int g_burstId = -2;
static void NeckBurst(DWORD corpse)
{
    __try {
        if (*(volatile int*)0x666DF8 >= 0x38) return;            // keep 8 of the 64 effect slots free
        if (g_burstId == -2) g_burstId = ((int (__cdecl*)(const char*))0x40E440)("blood_hit_0");
        if (g_burstId < 0) return;
        int skel = *(volatile int*)(corpse + 0x248);
        int slot = *(volatile int*)(0x6B70DC + 5 * 4);            // gib type 5 = head -> limb slot
        if (skel < 0 || slot < 0) return;
        int point = *(volatile int*)(0x6B7244 + (skel * 0xB4 + slot) * 4);
        if (point < 0) return;
        DWORD h = *(volatile DWORD*)(corpse + 0x14);
        int r = ((int (__cdecl*)(int, DWORD, DWORD, DWORD, DWORD, DWORD, int, DWORD))0x40E5C0)(
            g_burstId, *(volatile DWORD*)(corpse + 0x98), corpse + 0x1C, corpse + 0x28, 0, h, point, h);
        if (GoreLogOk()) Log("gore: exit-wound blood burst on corpse %08X (point %d) -> %d", corpse, point, r);
    } __except (1) { Log("gore: exit-wound burst raised an exception - skipped"); }
}

// G1 wound sides (bind pose, mesh space: y up, +z = the thug's front, +x = the thug's RIGHT [left-handed, to check])
enum WoundSide { W_FACE, W_FOREHEAD, W_BETWEEN_EYES, W_BACK, W_LOWER_BACK, W_RIGHT_TEMPLE, W_LEFT_TEMPLE };
struct HeadWoundKill { const char* anim; const char* name; WoundSide entry, exit; float dy; };   // v0.48: dy = height shift (animation check)
static const HeadWoundKill kHeadWoundKills[] = {   // the author's baseline (Nov 8 2026)
    { "male_qk_pstl_head",   "pistol: shot to the back of the head", W_LOWER_BACK,   W_BETWEEN_EYES },
    { "male_qk_pstl_smshst", "pistol: smash over head, shoot face",  W_FACE,         W_BACK, -0.07f },
    { "male_qk_pstl_fakeot", "pistol: fake-out head shot",           W_RIGHT_TEMPLE, W_LEFT_TEMPLE },
    { "male_qk_pstl_tapsht", "pistol: tap on shoulder head shot",    W_FACE,         W_BACK, -0.08f },
    { "male_hs_kill_p",      "pistol: human shield execution",       W_BACK,         W_FACE },
    { "male_qk_hrfl_down",   "rifle: shoulder knockdown and shoot",  W_FACE,         W_BACK },
    { "male_qk_hrfl_pstl",   "rifle: toss rifle, left pistol",       W_BETWEEN_EYES, W_BACK, -0.06f },
    { "male_hs_hrfl_kill",   "rifle: human shield execution",        W_FACE,         W_BACK },
    { "male_qk_sg1_rit",     "shotgun: no-look blast",               W_FACE,         W_BACK },
};
// one wound: entry = small hole + blood round, exit = bigger splat + blood running down. Each start point sits
// outside the head and the ray points INTO it; flag 1 clips +-size along the ray, so a box reaches the near
// surface (face ~ +0.10, back ~ -0.10, temples ~ +-0.08) but not the far side.
static int PaintWound(DWORD mesh, WoundSide s, bool entry, float jx, float jy)
{
    float y; int n = 0;
    switch (s) {
    case W_FACE: case W_FOREHEAD: case W_BETWEEN_EYES:
        y = (s == W_FOREHEAD ? 1.71f : s == W_BETWEEN_EYES ? 1.67f : 1.64f) + jy;
        if (entry) {
            n += PaintLocal(HitTex(),  mesh, jx, y, 0.12f, 0, 0, -1, 0.06f, 1);
            n += PaintLocal(ShotTex(), mesh, jx, y - 0.01f, 0.14f, 0, 0, -1, 0.11f, 1);
        } else {
            n += PaintLocal(ShotTex(), mesh, jx, y, 0.15f, 0, 0, -1, 0.13f, 1);
            n += PaintLocal(ShotTex(), mesh, jx * 2, y - 0.07f, 0.15f, 0, 0, -1, 0.09f, 1);
        }
        break;
    case W_BACK: case W_LOWER_BACK:
        y = (s == W_LOWER_BACK ? 1.60f : 1.66f) + jy;
        if (entry) {
            n += PaintLocal(HitTex(),  mesh, jx, y, -0.12f, 0, 0, 1, 0.06f, 1);
            n += PaintLocal(ShotTex(), mesh, jx, y - 0.01f, -0.14f, 0, 0, 1, 0.11f, 1);
        } else {
            n += PaintLocal(ShotTex(), mesh, jx, y, -0.15f, 0, 0, 1, 0.13f, 1);
            n += PaintLocal(ShotTex(), mesh, jx * 2, y - 0.10f, -0.15f, 0, 0, 1, 0.11f, 1);   // down the neck
        }
        break;
    case W_RIGHT_TEMPLE: case W_LEFT_TEMPLE: {
        float sx = s == W_RIGHT_TEMPLE ? 1.0f : -1.0f;   // outside x, ray towards the middle
        y = 1.68f + jy;
        if (entry) {
            n += PaintLocal(HitTex(),  mesh, sx * 0.12f, y, 0.02f + jx, -sx, 0, 0, 0.06f, 1);
            n += PaintLocal(ShotTex(), mesh, sx * 0.14f, y - 0.01f, 0.02f + jx, -sx, 0, 0, 0.10f, 1);
        } else {
            n += PaintLocal(ShotTex(), mesh, sx * 0.15f, y, 0.02f + jx, -sx, 0, 0, 0.12f, 1);
            n += PaintLocal(ShotTex(), mesh, sx * 0.15f, y - 0.09f, jx * 2, -sx, 0, 0, 0.09f, 1);
        }
        break; }
    }
    return n;
}
// G1: wounds when a quick-kill head does NOT explode: the kill's entry + exit spots (unknown kill = face -> back)
static void PaintHeadWounds(DWORD corpse)
{
    DWORD mesh = CorpseMesh(corpse);
    if (!mesh) { Log("gore: head wounds - corpse %08X has no mesh", corpse); return; }
    if (!DecalRoom(0.9f, 12)) { Log("gore: head wounds skipped (decal memory / records low: %u of %u KB, %d records free)", ArenaUsed() / 1024, ArenaLimit() / 1024, FreeDecalRecords()); return; }
    char anim[32]; CorpseAnimName(corpse, anim, sizeof(anim));
    const HeadWoundKill* k = nullptr;
    for (const auto& w : kHeadWoundKills) if (anim[0] && strstr(anim, w.anim)) { k = &w; break; }
    WoundSide in = k ? k->entry : W_FACE, out = k ? k->exit : W_BACK;
    float dy = k ? k->dy : 0;
    float jx = g_goreVary ? Jit(0.025f) : 0, jy = (g_goreVary ? Jit(0.02f) : 0) + dy;
    int n = PaintWound(mesh, in, true, jx, jy);
    n += PaintWound(mesh, out, false, g_goreVary ? Jit(0.025f) : 0, (g_goreVary ? Jit(0.02f) : 0) + dy);
    if (GoreLogOk()) Log("gore: head wounds on corpse %08X, anim '%s' = %s: %d of 4 decals, decal memory %u KB, %d records free",
                         corpse, anim, k ? k->name : "unknown kill (face -> back of head)", n, ArenaUsed() / 1024, FreeDecalRecords());
    NeckBurst(corpse);   // v0.46
}

// G1 decision. site 0 = corpse update (trigger fires now), 1 = corpse creation (trigger may have passed already).
struct GibChoice { DWORD corpse, handle, tick; bool gib; };
static GibChoice g_gibChoice[32];
static int g_gibChoiceNext = 0;
static int g_gibDecisions = 0;
static bool __cdecl GibHeadDecide(DWORD corpse, int site, int curFrame)
{
    const char* where = site ? "corpse creation" : "corpse update";
    __try {
        if (site == 1) {   // the game only gibs here if the gib-head frame is already behind the current frame
            int trig = ((int (__cdecl*)(int, int))0x5299C0)(*(volatile int*)0x61F0E0, *(volatile int*)(corpse + 0x254));
            double lim = (double)curFrame * *(float*)0x5F5B3C * *(float*)0x5F5B38 * *(float*)0x5F52F0;
            if (!((double)trig < lim)) return true;   // not reached yet: the game's own frame test says no, the corpse update decides later
        }
        DWORD p = *(volatile DWORD*)0x6B70FC;
        DWORD pl = *(volatile DWORD*)0x7CF804;
        bool envKill = *(volatile DWORD*)0x7D112C != 0;
        bool flag = pl && *(volatile BYTE*)(pl + 0x1F3) != 0;
        int state = p ? *(volatile int*)(p + 0x860) : -1;
        DWORD handle = *(volatile DWORD*)(corpse + 0x14);
        bool victim = p && *(volatile DWORD*)(p + 0x87C) == handle;   // the corpse of the last quick-kill / shield victim
        bool retailCancel = !envKill && p && !flag && (state == 4 || state == 8);
        bool qk = retailCancel || (!envKill && p && !flag && victim);
        if (!qk) {
            if (GoreLogOk()) Log("gore: head gib (%s) corpse %08X - not a quick kill (state %d, env %d) -> GIB as usual", where, corpse, state, envKill);
            return true;
        }
        char anim[32];
        bool named = CorpseAnimName(corpse, anim, sizeof(anim));
        // v0.48.3: interrogation deaths (Piranha: gib-head trigger + skull_fish GibProp) also leave the victim's handle
        // at +0x87C - only quick-kill / human-shield death anims are decided here, the rest gib as in retail
        if (named && !strstr(anim, "_qk_") && !strstr(anim, "_hs_") && !strstr(anim, "male_sm_")) {
            if (GoreLogOk()) Log("gore: head gib (%s) corpse %08X - '%s' is not a quick kill (interrogation / scripted) -> GIB as usual", where, corpse, anim);
            return true;
        }
        if (named && IsSlaughterAnim(anim)) {   // v0.45: Slaughter = retail
            if (GoreLogOk()) Log("gore: head gib (%s) corpse %08X - Slaughter kill '%s' -> GIB as usual", where, corpse, anim);
            return true;
        }
        // once per kill: a corpse decided before keeps its answer
        DWORD now = GetTickCount();
        for (auto& c : g_gibChoice)
            if (c.corpse == corpse && c.handle == handle && now - c.tick < 60000) {
                if (GoreLogOk()) Log("gore: head gib (%s) corpse %08X - already decided: %s", where, corpse, c.gib ? "GIB" : "no gib");
                return c.gib;
            }
        bool gib; const char* why;
        if (g_goreHeads >= 2)      { gib = true;  why = "Always"; }
        else if (g_goreHeads <= 0) { gib = false; why = "Off"; }
        else                       { gib = (rand() & 1) != 0; why = "Random 50-50"; }
        GibChoice& c = g_gibChoice[g_gibChoiceNext++ % 32];
        c.corpse = corpse; c.handle = handle; c.tick = now; c.gib = gib;
        ++g_gibDecisions;
        Log("gore: quick-kill head gib #%d (%s) corpse %08X state %d -> %s (%s)", g_gibDecisions, where, corpse, state, gib ? "GIB" : "NO GIB", why);
        bool headThere = *(volatile DWORD*)(corpse + 0x5DC) == 0;
        if (!gib && headThere) PaintHeadWounds(corpse);
        return gib;
    } __except (1) {
        Log("gore: head gib decision raised an exception (corpse %08X) - head gibs as before", corpse);
        return true;
    }
}
static __declspec(naked) void Stub_GibHeadUpdate()
{
    __asm {
        push 0
        push 0
        push ebp                 // ebp = the corpse in 0x411E50
        call GibHeadDecide
        add  esp, 12
        ret
    }
}
static __declspec(naked) void Stub_GibHeadCreate()
{
    __asm {
        mov  eax, [esp + 0x38]   // the corpse's current death-anim frame (the game reads it as [esp+0x3C] after 2 pushes)
        push eax
        push 1
        push ebp                 // ebp = the new corpse in 0x413C50
        call GibHeadDecide
        add  esp, 12
        ret
    }
}

// G4a: wrapper around the gib call (0x411870, esi = corpse, cdecl 9 arguments, type first). After a HEAD gib
// (type 5, the head stub slot +0x5DC filled by this call) the chest / shoulder and upper back get blood splats -
// painted on the corpse AFTER the gib, so they are not lost like the grab-finish decal.
static DWORD g_gibRet = 0, g_gibType = 0, g_gibHeadBefore = 0;
static void __cdecl AfterGib(DWORD corpse)
{
    if (g_gibType != 5) return;
    __try {
        if (g_gibHeadBefore != 0 || *(volatile DWORD*)(corpse + 0x5DC) == 0) return;   // not a new head gib
    } __except (1) { return; }
    if (!g_goreClothes) return;
    DWORD mesh = CorpseMesh(corpse);
    if (!mesh) return;
    if (!DecalRoom(0.9f, 12)) { Log("gore: clothes blood skipped (decal memory / records low: %u of %u KB, %d records free)", ArenaUsed() / 1024, ArenaLimit() / 1024, FreeDecalRecords()); return; }
    float j = Jit(0.03f);
    int n = 0;
    // v0.45: all 8 cm higher (user: the splats sat below the neck line)
    // v0.46: chest = dense splat + splash on top + blood running down from the neck (user: the chest was weak)
    n += PaintLocal(SpatTex(TX_DENSE), mesh, j, 1.40f, 0.30f, 0, 0, -1, 0.28f, 1);
    n += PaintLocal(SpatTex(TX_DENSE), mesh, -j, 1.38f, 0.30f, 0, 0, -1, 0.24f, 1);   // v0.46.2: 2nd layer = more solid
    n += PaintLocal(SpatTex(TX_SPLASH), mesh, -j, 1.42f, 0.30f, 0, 0, -1, 0.22f, 1);
    n += PaintLocal(SpatTex(TX_DRIP), mesh, j * 2, 1.30f, 0.30f, 0, 0, -1, 0.20f, 1);
    // v0.46.1: the band between the neck stump and the chest stayed clean (it slopes up towards the neck, so a
    // straight-on stamp misses it): one stamp on the collar line + one from above-front at 45 degrees
    n += PaintLocal(SpatTex(TX_DENSE), mesh, -j, 1.53f, 0.26f, 0, 0, -1, 0.14f, 1);
    n += PaintLocal(SpatTex(TX_SPLASH), mesh, j, 1.64f, 0.17f, 0, -0.7071f, -0.7071f, 0.15f, 1);
    n += PaintLocal(SpatTex(TX_RND), mesh, -j, 1.64f, -0.17f, 0, -0.7071f, 0.7071f, 0.13f, 1);   // same on the back
    n += PaintLocal(ShotTex(), mesh, (rand() & 1) ? 0.13f : -0.13f, 1.50f, 0.25f, 0, 0, -1, 0.20f, 1);  // shoulder (front)
    n += PaintLocal(ShotTex(), mesh, -j, 1.50f, -0.30f, 0, 0, 1, 0.28f, 1);                      // upper back / neck
    n += PaintLocal(ShotTex(), mesh, j * 2, 1.38f, -0.30f, 0, 0, 1, 0.22f, 1);                   // running down the back
    if (GoreLogOk()) Log("gore: head gib on corpse %08X -> clothes blood %d of 10 decals (chest x4, collar x2, shoulder, upper back x3), decal memory %u KB, %d records free",
                         corpse, n, ArenaUsed() / 1024, FreeDecalRecords());
}
// v0.48.1: normal GUNFIRE head gibs (calls at 0x414A1B / 0x414AF8 = returns 0x414A20 / 0x414AFD, gib type 5 = head):
// [Gore] GunfireHeads 0 Normal (game decides), 1 Random 50-50, 2 Off. Skipping = the gib function is not called
// (the caller only reads its own fields afterwards); the game's bullet mark stays as the wound.
static int g_goreGunHeads = 0;
static int g_gunHeadLogs = 0;
static int __cdecl GunfireHeadSkip(DWORD ret, DWORD type)
{
    if (type != 5 || g_goreGunHeads <= 0 || g_goreGunHeads >= 3 || (ret != 0x414A20 && ret != 0x414AFD)) return 0;
    bool skip = g_goreGunHeads >= 2 || (rand() & 1);
    if (g_gunHeadLogs++ < 60) Log("gore: gunfire head gib -> %s (%s)", skip ? "NO GIB" : "GIB", g_goreGunHeads >= 2 ? "Off" : "Random 50-50");
    return skip ? 1 : 0;
}
// v0.50.8: [Gore] GunfireHeads 3 = "Critical hits": a head-shot KILL with ANY gun gibs the head with CritChance %.
// Corpse creation 0x413C50, block 0x4148D8: ebx = the dying entity, ebp = the new corpse, [ebx+0x9D8] = gib spot of the
// last hit (5 = head), [ebx+0x9D0] bit 2 = the weapon may gib (pistols: no) -> then rand < 0.2 (bit 4) / 0.1 -> gib
// path 0x414989 (gore setting, entity "no gib" flag, then the head goes straight to the gib call 0x414A1B).
// Hooked at 0x4148F7 (mov ecx,[ebx+0x9D0]): 1 = go to the gib path, 2 = no gib (0x41492D), 0 = the game's own test.
static int g_goreCritPct = 25;
static int g_critLogs = 0;
static int g_gunPool = 1;                 // v1.63: [Gore] GunInterrogationPool - blood pool after the gun interrogation kill
// ---- v1.63: extra flying chunks on a head gib (user: the 2004 Flashback video shows a big head piece plus 3-4
// fist-sized chunks). The gib code 0x411870 spawns its ONE piece with 0x4AE090(model, pos xyz, frame 0x24 bytes,
// flags 0x43, 0x2000, [0x61E95C], 10.0, lifetime, 0, -1, trail effect) = 21 dwords (call at 0x411C4D), then sets
// its velocity (0x53FFA0 / 0x53FE40 on [piece + 0x234]). The model comes from 0x529E30(name) with the names in the
// class record (0x6B72D0 + class * 0x2D0 + slot * 0x18; slot 0 = head "limb-neck", 1 = left arm "Gib_small").
// After the head piece we spawn [Gore] HeadGibChunks more with the arm chunk model, thrown up and out at random.
static int g_headChunks = 3;
static int g_chunkLogs = 0;
static bool g_chunkSpawnOk = true;
typedef DWORD (__cdecl* GibSpawn_t)(DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD,
                                    DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD);
// v1.63: is a file in the player's mini.vpp? (its name directory is at the start of the file)
static bool MiniHas(const char* name)
{
    static char buf[262144]; static size_t n = 0; static bool read = false;
    if (!read) {
        read = true;
        char exe[MAX_PATH], q[MAX_PATH]; GetModuleFileNameA(NULL, exe, MAX_PATH); if (char* z = strrchr(exe, '\\')) *z = 0;
        snprintf(q, MAX_PATH, "%s\\dvd_pc\\data\\mini.vpp", exe);
        if (FILE* f = fopen(q, "rb")) { n = fread(buf, 1, sizeof(buf), f); fclose(f); }
    }
    size_t l = strlen(name);
    for (size_t i = 0; i + l <= n; ++i) if (!_strnicmp(buf + i, name, l)) return true;
    return false;
}
static float ChunkRand(float lo, float hi) { return lo + (hi - lo) * (rand() / (float)RAND_MAX); }
// ---- v1.66 (user, Nov 24): head-pop blood + bleeding gib pieces. Both use the game's blood drop maker
// 0x41F5C0(handle, point, pos*, count, ms between, factor, type): drops fall from pos and land as floor splats.
// count -> round(count * 0.667) drops, halved when type = -1 (free-standing). At most 10 drop makers at once
// ([0x6D89A8], cap 0x41F60F) - we keep 3 free for quick kills.
// a) Head pop: the gib code 0x411870 starts ~40 drops (53 with a big splat) on the corpse's NECK point, 33 / 66 ms
//    apart (call 0x411D2C). They follow the body down and land on one spot = the "pool at the neck" (the retail
//    20-mark floor pool hid it; ours keeps 300 marks). Splatter: 3/4 of them fall at once around where the head popped
//    (12 spots, 0.1 - 0.75 m out, 3 drops each), a quarter stays on the neck (small puddle where he lands).
// b) Gib pieces (head piece, chunks, arm / leg pieces): a drop every ~90 ms while a piece flies, a splat where it stops.
static int g_headSplatter = 1;      // [Gore] HeadPopSplatter
static int g_pieceBlood = 1;        // [Gore] GibPieceBlood
typedef int (__cdecl* Drops_t)(DWORD, int, float*, int, int, DWORD, int);
static int DropMakersFree() { __try { return 10 - *(volatile int*)0x6D89A8; } __except (1) { return 0; } }
static void FreeDrops(const float* pos, int drops, int ms)        // about `drops` free-standing drops
{
    float p[3] = { pos[0], pos[1], pos[2] };
    int count = drops * 3;                                         // x 0.667 x 0.5 (type -1) = drops
    __try { ((Drops_t)0x41F5C0)(0xFFFFFFFF, -1, p, count, ms, 0x3F59999A, -1); } __except (1) {}
}
// ---- v1.118: GUNFIRE WALL BLOOD (notes\RESEARCH_GUNFIRE_WALL_BLOOD_2026-11-28.md). The game's own bullet splatter
// (0x41F0F0 -> world decal list 0x40B040) never shows on PC. Every bleeding bullet hit on a character calls the body
// mark 0x41F360(victim, pos*, shot*, a, b) - Path A 0x41FE90 and Path B 0x500EBD. After it we cast a ray along the
// bullet (shot +0x18) from just behind the victim and stamp a spatter splat where it meets a wall / floor / object with
// the splat system bullet holes and drop landings use (0x40BB00; argument setup ported from the drop landing
// 0x41F76E..0x41F950). [Gore] GunfireWallBlood 1 = on (Extended preset), 0 = off (retail); GunWallBloodSize x;
// GunWallBloodRange m. Throttle: one stamp per 120 ms overall, 6 per victim a second.
static int g_gunWall = 1;
static float g_gunWallSize = 1.0f, g_gunWallRange = 2.5f;
static int g_gunWallLog = 0;
static long g_gunWallStamps = 0, g_gunWallMiss = 0, g_gunWallCalls[2] = { 0, 0 };
typedef int (__cdecl* BodyMark_t)(DWORD, float*, BYTE*, DWORD, DWORD);
static int WallStamp(DWORD tex, BYTE* out, float half)
{
    if (!tex || half < 0.02f) return 0;
    int ok = 0;
    __try {
        DWORD obj = ((DWORD (__cdecl*)(DWORD))0x4A9460)(*(DWORD*)(out + 0x2C));
        DWORD surf = ((DWORD (__cdecl*)(BYTE*))0x495400)(out + 0x30);
        if (surf && ((*(volatile DWORD*)(surf + 0x1C) >> 20) & 1)) return 0;                // the game's no-decal surface
        if (obj && *(volatile int*)(obj + 0x10) == 8 && (*(volatile DWORD*)(obj + 0x268) & 0x4000)) return 0;
        DWORD mat = ((DWORD (__cdecl*)(BYTE*))0x4953E0)(out + 0x30);
        BYTE b9 = (BYTE)((DWORD (__cdecl*)(DWORD))0x4A3A60)(mat);
        int id = -1; bool go = true;
        if (surf) {                                                                       // movers (0x41F897)
            DWORD f = *(volatile DWORD*)(surf + 0x1C);
            if ((f >> 17) & 1 || (f >> 19) & 1) { id = *(volatile int*)(surf + 0x34); if ((f >> 16) & 1) go = false; }
            if (obj && *(volatile int*)(obj + 0x10) == 8) {
                DWORD e = ((DWORD (__cdecl*)(DWORD))0x4A5080)(*(volatile DWORD*)(obj + 0x4C));
                if (e && (*(volatile DWORD*)(e + 0x2B4) & 0x80000)) id = *(volatile int*)(e + 0xC);
            }
        }
        if (!go) return 0;
        DWORD light[4] = { 0, 0, 0, 0 };
        ((void (__thiscall*)(DWORD*))0x540230)(light);
        ((void (__cdecl*)(BYTE*, DWORD*))0x4A1690)(out + 0x30, light);
        BYTE b7 = (BYTE)((DWORD (__cdecl*)(BYTE*))0x4A1670)(out + 0x30);
        DWORD hs; memcpy(&hs, &half, 4);
        ((void (__cdecl*)(DWORD, BYTE*, BYTE*, DWORD, DWORD, DWORD, DWORD, int, DWORD, int, int, DWORD*))0x40BB00)
            (tex, out, out + 0xC, hs, surf, obj, b7, id, b9, 1, 1, light);
        ok = 1;
    } __except (1) { static int ex = 0; if (ex++ < 3) Log("gun wall blood: stamp raised an exception - skipped"); }
    return ok;
}
static void GunWallBlood(DWORD victim, const float* pos, const float* dir)
{
    static DWORD lastAll = 0; static DWORD vic[8] = { 0 }, vicT[8] = { 0 }; static int vicN[8] = { 0 };
    DWORD now = GetTickCount();
    if (now - lastAll < 120) return;
    int slot = -1, oldest = 0;
    for (int i = 0; i < 8; ++i) { if (vic[i] == victim) { slot = i; break; } if (vicT[i] < vicT[oldest]) oldest = i; }
    if (slot < 0) { slot = oldest; vic[slot] = victim; vicT[slot] = now; vicN[slot] = 0; }
    if (now - vicT[slot] > 1000) { vicT[slot] = now; vicN[slot] = 0; }
    if (vicN[slot] >= 6) return;
    float len = sqrtf(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
    if (len < 0.01f || len > 1000.0f) return;
    float d[3] = { dir[0] / len, dir[1] / len, dir[2] / len };
    static float from[3], to[3]; static BYTE out[256];
    for (int k = 0; k < 3; ++k) { from[k] = pos[k] + d[k] * 0.35f; to[k] = pos[k] + d[k] * g_gunWallRange; }
    char hit = 0;
    __try { ((void (__cdecl*)())0x495310)(); hit = ((char (__cdecl*)(float*, float*, BYTE*, int))0x544240)(from, to, out, 0); }
    __except (1) { hit = 0; }
    lastAll = now;
    if (!hit) { ++g_gunWallMiss; return; }
    __try {                                                                                // never paint a character
        DWORD obj = ((DWORD (__cdecl*)(DWORD))0x4A9460)(*(DWORD*)(out + 0x2C));
        if (obj && (obj == victim || *(volatile int*)(obj + 0x10) == *(volatile int*)(victim + 0x10))) { ++g_gunWallMiss; return; }
    } __except (1) { return; }
    float* hp = (float*)out; float* nrm = (float*)(out + 0xC);
    float dx = hp[0] - pos[0], dy = hp[1] - pos[1], dz = hp[2] - pos[2];
    float dist = sqrtf(dx * dx + dy * dy + dz * dz);
    float fall = dist <= 0.8f ? 1.0f : dist >= g_gunWallRange ? 0.6f : 1.0f - 0.4f * (dist - 0.8f) / (g_gunWallRange - 0.8f);
    float half = (0.10f + (rand() % 100) * 0.0010f) * fall * g_gunWallSize;              // 0.10 - 0.20 m
    static const int kWall[8] = { 0, 1, 2, 4, 6, 7, 8, 11 };
    int n = 0, tx;
    if (nrm[1] > 0.7f) tx = (rand() & 1) ? 5 : TX_SPLASH;                                   // floor: drops / splash
    else tx = kWall[rand() % 8];
    n += WallStamp(SpatTex(tx), out, half);
    if (n && nrm[1] <= 0.7f && rand() % 3 == 0) n += WallStamp(SpatTex(TX_STREAK), out, half * 0.8f);   // spray streak
    if (n && fabsf(nrm[1]) < 0.5f && rand() % 4 == 0) {                                     // steep wall: a run-down drip
        float keep[3] = { hp[0], hp[1], hp[2] };
        hp[1] -= half * 0.6f;
        n += WallStamp(SpatTex(TX_DRIP), out, half * 0.6f);
        hp[0] = keep[0]; hp[1] = keep[1]; hp[2] = keep[2];
    }
    if (n && dist < 1.2f && DropMakersFree() > 3) {
        float p[3] = { hp[0] - d[0] * 0.05f, hp[1] - d[1] * 0.05f, hp[2] - d[2] * 0.05f };
        FreeDrops(p, 2 + rand() % 2, 15);
    }
    if (n) { ++vicN[slot]; g_gunWallStamps += 1; } else ++g_gunWallMiss;
    if (g_gunWallLog && (g_gunWallStamps + g_gunWallMiss) % 25 == 1)
        Log("gun wall blood: %ld stamped, %ld no wall in reach (calls path A %ld / B %ld); last %.2f m away, normal %.2f %.2f %.2f, half %.2f, %d splats",
            g_gunWallStamps, g_gunWallMiss, g_gunWallCalls[0], g_gunWallCalls[1], dist, nrm[0], nrm[1], nrm[2], half, n);
}
static int __cdecl Hook_GunMarkA(DWORD v, float* pos, BYTE* shot, DWORD a, DWORD b)
{
    int r = ((BodyMark_t)0x41F360)(v, pos, shot, a, b);
    ++g_gunWallCalls[0];
    if (g_gunWall && pos && shot) __try { GunWallBlood(v, pos, (float*)(shot + 0x18)); } __except (1) {}
    return r;
}
static int __cdecl Hook_GunMarkB(DWORD v, float* pos, BYTE* shot, DWORD a, DWORD b)
{
    int r = ((BodyMark_t)0x41F360)(v, pos, shot, a, b);
    ++g_gunWallCalls[1];
    if (g_gunWall && pos && shot) __try { GunWallBlood(v, pos, (float*)(shot + 0x18)); } __except (1) {}
    return r;
}
static void GunWallInstall(const char* ini)
{
    char v[32];
    g_gunWall = GetPrivateProfileIntA("Gore", "GunfireWallBlood", 1, ini) ? 1 : 0;
    GetPrivateProfileStringA("Gore", "GunWallBloodSize", "1.0", v, sizeof(v), ini); g_gunWallSize = (float)atof(v);
    if (g_gunWallSize < 0.2f) g_gunWallSize = 0.2f; if (g_gunWallSize > 4.0f) g_gunWallSize = 4.0f;
    GetPrivateProfileStringA("Gore", "GunWallBloodRange", "2.5", v, sizeof(v), ini); g_gunWallRange = (float)atof(v);
    if (g_gunWallRange < 1.0f) g_gunWallRange = 1.0f; if (g_gunWallRange > 6.0f) g_gunWallRange = 6.0f;
    g_gunWallLog = GetPrivateProfileIntA("Developer", "GunWallLog", 0, ini) ? 1 : 0;
    PatchCall(0x41FE90, (void*)Hook_GunMarkA, 0x41F360);   // always hooked; the switch is read per hit
    PatchCall(0x500EBD, (void*)Hook_GunMarkB, 0x41F360);
    Log("gun wall blood: %s (size x%.2f, reach %.1f m)", g_gunWall ? "on" : "off (retail)", g_gunWallSize, g_gunWallRange);
}
static bool HookBone(DWORD ent, const char* bone, float upOff, float fwdOff, float* out);
static void GunPoolPush(const float* head, DWORD room, DWORD corpse, DWORD due);   // v1.144
extern bool g_boneRaw;
struct SplatSpot { float p[3]; DWORD due; };
static SplatSpot g_splat[24]; static int g_splatN = 0;
static int g_splatLogs = 0;
// ---- v1.70 (user, Nov 24): the stump keeps bleeding once the headless body has come to rest - a few spurts from the
// neck over ~6 s, each weaker and further apart, each with a few drops (a small fresh pool where the stump points).
// [Gore] StumpBleed. Registered at the head gib (Hook_HeadDrops, type 5), run by GibBloodTick.
static int g_stumpBleed = 1;
struct StumpBleed { DWORD handle, start, still, next; float last[3]; int n; bool rest, hadRag; };
static StumpBleed g_stumpList[8]; static int g_stumpN = 0;
static int g_spurtId = -2, g_spurtLogs = 0;
static void StumpRegister(DWORD handle)
{
    if (!g_stumpBleed || !handle) return;
    for (int i = 0; i < g_stumpN; ++i) if (g_stumpList[i].handle == handle) return;
    if (g_stumpN >= 8) return;
    StumpBleed& s = g_stumpList[g_stumpN++];
    s.handle = handle; s.start = s.still = GetTickCount(); s.next = 0; s.n = 0; s.rest = false; s.hadRag = false;
    s.last[0] = s.last[1] = s.last[2] = 0;
}
static const DWORD kSpurtGap[5] = { 0, 900, 1900, 3100, 4600 };
static bool StumpSpurt(DWORD corpse, int n)
{
    // v1.72 (user: 1.70 spurts floated off the body / came out inside it / between the legs, with ragdolls OFF too):
    // qk_gullet has its spray position authored INTO the effect for a standing lift-and-shoot victim, so on a body
    // lying down it lands in the legs / the floor. Now the gib pieces' own blood_spray (sprays where it is placed,
    // effect id [0x6B6A04]) on the neck point, plus the blood_hit_0 burst on the first spurt.
    if (*(volatile int*)0x666DF8 >= 0x38) return false;                 // keep 8 of the 64 effect slots free
    if (g_spurtId == -2) {
        g_spurtId = *(volatile int*)0x6B6A04;                             // blood_spray (the gib pieces' trail)
        if (g_spurtId <= 0) g_spurtId = ((int (__cdecl*)(const char*))0x40E440)("blood_spray");
        if (g_burstId == -2) g_burstId = ((int (__cdecl*)(const char*))0x40E440)("blood_hit_0");
        Log("gore: stump bleed - spurt effect blood_spray id %d, burst blood_hit_0 id %d", g_spurtId, g_burstId);
    }
    if (g_spurtId < 0) return false;
    // v1.136 (Deck 1.134: "the blood burst firing off inside the lower parts of bodies after a head pop"; log: rest found
    // with the head bone 19 cm over the floor = right): the spurts were glued to the neck ATTACH POINT, which on a body
    // that has lain down (ragdoll or death anim) resolves into the lower body. They now go to a WORLD spot read from the
    // bones the same moment: the neck = head bone a quarter of the way toward spine1 (the stump end), not attached.
    float hp[3], sp[3], np[3];
    // v1.137 (Deck 1.136 screens: the spurts still float beside the hips): the bones are read BOTH ways - raw (the matrices
    // as the game last drew them) and re-evaluated (0x529800 = pose from the animation tracks, which after a ragdoll may
    // be the death animation's pose, not the fallen body). If they disagree by > 15 cm the raw read is used.
    float hr[3], hu[3];
    g_boneRaw = true; bool okR = HookBone(corpse, "male-head", 0, 0, hr); g_boneRaw = false;
    bool okU = HookBone(corpse, "male-head", 0, 0, hu);
    if (!okR && !okU) return false;
    float dd = okR && okU ? sqrtf((hr[0]-hu[0])*(hr[0]-hu[0]) + (hr[1]-hu[1])*(hr[1]-hu[1]) + (hr[2]-hu[2])*(hr[2]-hu[2])) : 0;
    bool useRaw = okR && (!okU || dd > 0.15f);
    if (n == 0 && g_spurtLogs < 10) Log("gore: stump bleed - head bone raw %.2f %.2f %.2f / evaluated %.2f %.2f %.2f (%.2f m apart) -> %s",
                                        hr[0], hr[1], hr[2], hu[0], hu[1], hu[2], dd, useRaw ? "raw" : "evaluated");
    for (int k = 0; k < 3; ++k) hp[k] = useRaw ? hr[k] : hu[k];
    g_boneRaw = useRaw; bool okS = HookBone(corpse, "male-spine1", 0, 0, sp); g_boneRaw = false;
    if (okS) for (int k = 0; k < 3; ++k) np[k] = hp[k] + 0.25f * (sp[k] - hp[k]);
    else for (int k = 0; k < 3; ++k) np[k] = hp[k];
    float body[3]; for (int k = 0; k < 3; ++k) body[k] = *(volatile float*)(corpse + 0x1C + 4 * k);
    float bx = np[0] - body[0], by = np[1] - body[1], bz = np[2] - body[2];
    if (bx * bx + by * by + bz * bz > 9.0f) return false;                // bone read not near the body: no spurt
    // v1.144 (user, 1.142 screens: the spurts / burst float above the stump - "looks strange"; picked: pool only): no spurts,
    // no burst, no drops. One blood pool (ec_bloodpool, the gun-kill pool) spreads from the neck spot on the floor,
    // re-spawned like the gun pool (5 x 20 s). Floor = the Punisher's feet when near, else 19 cm under the neck.
    // v1.146 (user picked "a few drops" - the particle pool cannot sit right at awkward angles): only the game's own
    // blood drops fall from the neck and leave floor splats where they land (always on the surface). 4 small waves
    // over ~5 s, fewer each time; no spray, no burst, no pool.
    static const int kDropN[4] = { 4, 3, 2, 2 };
    if (DropMakersFree() > 2) FreeDrops(np, kDropN[n < 4 ? n : 3], 25);
    if (g_spurtLogs++ < 10) Log("gore: stump bleed - drops %d from the neck %.2f %.2f %.2f (head bone %.2f %.2f %.2f, body %.2f %.2f %.2f)",
                                kDropN[n < 4 ? n : 3], np[0], np[1], np[2], hp[0], hp[1], hp[2], body[0], body[1], body[2]);
    return true;
}
static void StumpBleedTick(DWORD now)
{
    for (int i = 0; i < g_stumpN; ) {
        StumpBleed& s = g_stumpList[i];
        bool drop = now - s.start > 25000;                               // v1.71: a ragdoll may take up to ~10 s to end
        __try {
            DWORD c = drop ? 0 : ((DWORD (__cdecl*)(DWORD))0x4A8D20)(s.handle);
            if (!c) drop = true;
            else if (!s.rest) {
                // v1.71 (Deck screens: spurts between the legs / inside the body / under the floor): while a ragdoll moves
                // the body, its pose (bones, neck point) is NOT updated - only the physics pieces move - so wait until the
                // game ends the ragdoll (+0x294 slot back to -1 after it had one: 0x552F40 copies the pose back, 0x415DA0),
                // then the head bone must be still for 500 ms. No ragdoll at all (death animation only): after 3.5 s.
                int slot = *(volatile int*)(c + 0x294);
                if (slot != -1) { s.hadRag = true; s.still = now; }
                else if (s.hadRag || now - s.start > 3500) {
                    float p[3];
                    if (!HookBone(c, "male-head", 0, 0, p)) for (int k = 0; k < 3; ++k) p[k] = *(volatile float*)(c + 0x1C + 4 * k);
                    float dx = p[0] - s.last[0], dy = p[1] - s.last[1], dz = p[2] - s.last[2];
                    if (dx * dx + dy * dy + dz * dz > 0.0004f) { s.still = now; for (int k = 0; k < 3; ++k) s.last[k] = p[k]; }
                    else if (now - s.still > 500 && now - s.start > 1200) {
                        s.rest = true; s.next = now + 250;
                        if (g_spurtLogs < 10) Log("gore: stump bleed - corpse %08X at rest after %u ms (ragdoll %s), neck at %.2f %.2f %.2f",
                                                  c, now - s.start, s.hadRag ? "ended" : "none", p[0], p[1], p[2]);
                    }
                }
            } else if ((int)(now - s.next) >= 0) {
                if (StumpSpurt(c, s.n)) ++s.n;
                if (s.n >= 4) drop = true;                          // v1.146: 4 drop waves
                else s.next = now + (kSpurtGap[s.n] - kSpurtGap[s.n - (s.n > 0 ? 1 : 0)]) + (s.n == 0 ? 300 : 0);
            }
        } __except (1) { drop = true; }
        if (drop) { g_stumpList[i] = g_stumpList[--g_stumpN]; continue; }
        ++i;
    }
}
static DWORD FindChipper(const float* at, float maxD);   // v1.107 (wood chipper, below)
static void ChipperToWorld(DWORD c, const float* l, float* w);
extern int g_envKillBlood;
static int __cdecl Hook_HeadDrops(DWORD handle, int point, float* pos, int count, int ms, DWORD factor, int type)
{
    Drops_t orig = (Drops_t)0x41F5C0;
    if (type == 5) StumpRegister(handle);                                // v1.70
    if (!g_headSplatter || type != 5 || !pos) return orig(handle, point, pos, count, ms, factor, type);
    int r = 0;
    __try {
        // v1.67 (Deck log: "12 spots around 0.00 0.00 0.00"): pos is still empty here - the drop maker places its
        // drops from handle + point itself. The head is found on the corpse instead (head bone, else body + 1.5 m).
        float c[3] = { pos[0], pos[1], pos[2] };
        if (fabsf(c[0]) + fabsf(c[1]) + fabsf(c[2]) < 0.01f) {
            DWORD corpse = ((DWORD (__cdecl*)(DWORD))0x4A8D20)(handle);
            if (!corpse) return orig(handle, point, pos, count, ms, factor, type);
            float body[3]; for (int k = 0; k < 3; ++k) body[k] = *(volatile float*)(corpse + 0x1C + 4 * k);
            bool ok = HookBone(corpse, "male-head", 0, 0, c);
            float dx = c[0] - body[0], dy = c[1] - body[1], dz = c[2] - body[2];
            if (!ok || dx * dx + dy * dy + dz * dz > 9.0f)                   // no head bone / not near the body
                for (int k = 0; k < 3; ++k) c[k] = body[k] + (k == 1 ? 1.5f : 0.0f);
        }
        r = orig(handle, point, pos, count / 4 > 2 ? count / 4 : 2, ms, factor, type);          // the neck puddle
        // v1.107 (Deck 1.105: round blood spots on the chipper's top / sides): during the chipper death the head is
        // inside the machine and the 12 spots (up to 0.75 m around it) landed on the casing - at a chipper they go
        // in front of the opening instead
        if (DWORD ch = g_envKillBlood ? FindChipper(c, 1.5f) : 0) { float f[3] = { 0, 0.30f, 2.15f }; ChipperToWorld(ch, f, c); }
        DWORD now = GetTickCount(); int n = 0;
        for (int i = 0; i < 12 && g_splatN < 24; ++i, ++n) {
            float a = ChunkRand(0.0f, 6.2832f), d = 0.1f + 0.65f * sqrtf(ChunkRand(0.0f, 1.0f));
            SplatSpot& s = g_splat[g_splatN++];
            s.p[0] = c[0] + cosf(a) * d; s.p[1] = c[1] + ChunkRand(-0.05f, 0.15f); s.p[2] = c[2] + sinf(a) * d;
            s.due = now + i * 15;
        }
        if (g_splatLogs++ < 10) Log("gore: head pop blood - splatter: %d spots around %.2f %.2f %.2f + neck puddle (%d of %d; drop makers free %d)",
                                    n, c[0], c[1], c[2], count / 4, count, DropMakersFree());
    } __except (1) { Log("gore: head pop splatter raised an exception"); }
    return r;
}
struct BleedPiece { DWORD obj, handle, start, lastMove, nextDrip; float last[3]; bool moved, landed; int drips; };
static BleedPiece g_bleed[24]; static int g_bleedN = 0;
static int g_bleedLogs = 0, g_landLogs = 0;
static void BleedTrack(DWORD obj)
{
    if (!g_pieceBlood || !obj || g_bleedN >= 24) return;
    __try {
        BleedPiece& b = g_bleed[g_bleedN];
        b.obj = obj; b.handle = *(volatile DWORD*)(obj + 0x14); b.start = b.lastMove = GetTickCount(); b.nextDrip = b.start + 60;
        for (int k = 0; k < 3; ++k) b.last[k] = *(volatile float*)(obj + 0x1C + 4 * k);
        b.moved = b.landed = false; b.drips = 0;
        if (g_bleedLogs++ < 4) Log("gore: gib piece %08X handle %08X tracked at %.2f %.2f %.2f", obj, b.handle, b.last[0], b.last[1], b.last[2]);
        ++g_bleedN;
    } __except (1) {}
}
// ---- v1.76 (user, Nov 25): DEATH VARIETY ([Gore] DeathVariety, Extended Cut preset) - every new body (gunfire and
// standard quick kills) gets one of: the game's own way / death animation only / ragdoll at once / death animation
// then ragdoll at a random moment. While the death animation plays, a body touching a WALL or object goes limp at
// once (no sliding through it): the game's own contact query 0x5420B0(corpse, &normal) (the corpse update uses it to
// slide the body along walls, 0x4126A5); a contact whose normal is not mostly up (= not the floor) -> ragdoll.
// Ragdoll start = 0x552010(corpse, priority 1, -1). "Animation only" = corpse +0x664 |= 0x20000 (the game's own
// "no ragdoll at the end" bit, set at 0x412270 when a ragdoll comes too late). Not touched: environment kills /
// interrogation deaths (an interrogation or env kill running, or a male_ek_ / male_it_ / int_ death animation),
// hostage deaths (male_hs_), bodies the game marks no-ragdoll (0x20000 / 0x40000), corpses already ragdolling.
// Corpse pool: 64 x 0x668 at 0x6285A0, in use = vtable 0x5FF528; +0x294 ragdoll slot (-1 none), +0x234 physics body.
static int g_deathVariety = 0;
static int g_killTestVk = 0;                 // [Developer] KillTestKey: kills the nearest enemy (PC test rig)
static int g_loadPosVk = 0;                  // [Developer] LoadPositionKey: Load position (PC test rig)
static void LoadPosition();
struct DvBody { DWORD corpse, handle, born, at; int kind; bool done; int touch; };   // v1.113: touch = frames in wall contact
static int g_dvPoseShare = 45;               // v1.113: [Gore] DeathPoseShare - % of gunfire deaths that keep their death pose
static int g_dvCount[4] = { 0, 0, 0, 0 }, g_dvWall = 0, g_dvRandom = 0, g_dvTotal = 0;
static DvBody g_dv[64]; static int g_dvN = 0;
static int g_dvLogs = 0;
static DWORD g_dvSeen[64];                   // handle of the body already decided, per corpse pool slot
static const char* kDvNames[] = { "game's own", "animation only", "ragdoll at once", "animation then ragdoll" };
static bool DvRagdoll(DWORD c, const char* why)
{
    __try {
        *(volatile DWORD*)(c + 0x664) &= ~0x20000u;
        char ok = ((char (__cdecl*)(DWORD, int, int))0x552010)(c, 1, -1);
        if (g_dvLogs++ < 40) Log("death variety: corpse %08X ragdoll (%s) -> %s", c, why, ok ? "yes" : "no slot");
        return ok != 0;
    } __except (1) { return true; }
}
static void DeathVarietyTick()
{
    if (!g_deathVariety) { g_dvN = 0; return; }
    DWORD now = GetTickCount();
    bool special = false;
    __try { special = *(volatile DWORD*)kCurrentInterrogation != 0 || *(volatile DWORD*)0x7D112C != 0; } __except (1) {}
    // new bodies
    for (int i = 0; i < 64; ++i) {
        DWORD c = 0x6285A0 + i * 0x668;
        __try {
            if (*(volatile DWORD*)c != 0x5FF528) continue;
            DWORD h = *(volatile DWORD*)(c + 0x14);
            if (g_dvSeen[i] == h || g_dvN >= 64) continue;   // each body is decided once (was re-rolled after 15 s)
            g_dvSeen[i] = h;
            DvBody& b = g_dv[g_dvN++]; b.corpse = c; b.handle = h; b.born = now; b.done = false; b.kind = 0; b.at = 0; b.touch = 0;
            char anim[32]; CorpseAnimName(c, anim, sizeof(anim));
            DWORD fl = *(volatile DWORD*)(c + 0x664);
            bool skip = special || strstr(anim, "pnsh_") || strstr(anim, "_ek_") ||   /* v1.113: never Frank's own death */ strstr(anim, "_it_") || strstr(anim, "int_") || strstr(anim, "_hs_") ||
                        (fl & 0x40000) || ((fl & 0x20000) && !(fl & 0x80000)) || *(volatile int*)(c + 0x294) != -1;   // 0x80000 = the game's ragdoll start failed: we try again
            bool qk = strstr(anim, "_qk_") || strstr(anim, "male_sm_");
            if (skip) { b.done = true; if (g_dvLogs++ < 40) Log("death variety: corpse %08X '%s' - left as the game does it (flags %08X, slot %d, special %d)", c, anim, fl, *(volatile int*)(c + 0x294), special ? 1 : 0); continue; }
            int r = rand() % 100;
            // v1.87 (Deck: two armless men kept running, never fell): 'animation only' was picked for
            // male_flee_noarms (a RUNNING LOOP). Now 'animation only' only for real death / quick-kill animations
            // (_dth_ / _qk_); anything else (flee, noarms, stagger) runs and then collapses at a random moment.
            bool realDeath = strstr(anim, "_dth_") || strstr(anim, "_qk_");
            if (strstr(anim, "male_sm_")) b.kind = 0;                          // slaughter deaths - the game's own
            else if (!realDeath) b.kind = 3;
            else if (qk) b.kind = r < 60 ? 0 : 1;
            // v1.113 (user, Deck: "enemies still tend to fall to ragdoll fast and very rarely did I see enemies fall to
            // their no ragdoll poses"): was 15 game / 25 pose / 20 ragdoll at once / 40 anim then ragdoll after
            // 0.25 - 1.35 s. Now 10 / DeathPoseShare (45) / 10 / rest, the late ragdoll after 0.7 - 2.5 s.
            else {
                int pose = g_dvPoseShare < 0 ? 0 : g_dvPoseShare > 90 ? 90 : g_dvPoseShare;
                b.kind = r < 10 ? 0 : r < 10 + pose ? 1 : r < 20 + pose ? 2 : 3;
            }
            if (b.kind == 1) *(volatile DWORD*)(c + 0x664) |= 0x20000;
            if (b.kind == 3) b.at = now + 700 + rand() % 1800;
            ++g_dvCount[b.kind]; ++g_dvTotal;
            if (g_dvTotal % 10 == 0) Log("death variety so far: %d bodies - game's own %d, death pose %d, ragdoll at once %d, animation then ragdoll %d (late ragdoll %d, wall / object %d)",
                g_dvTotal, g_dvCount[0], g_dvCount[1], g_dvCount[2], g_dvCount[3], g_dvRandom, g_dvWall);
            if (b.kind == 0) b.done = true;
            if (g_dvLogs++ < 40) Log("death variety: corpse %08X '%s' -> %s", c, anim, kDvNames[b.kind]);
        } __except (1) {}
    }
    // running bodies
    for (int i = 0; i < g_dvN; ) {
        DvBody& b = g_dv[i]; bool drop = false;
        __try {
            DWORD c = b.corpse;
            if (*(volatile DWORD*)c != 0x5FF528 || *(volatile DWORD*)(c + 0x14) != b.handle) drop = true;
            else if (!b.done) {
                if (*(volatile int*)(c + 0x294) != -1) b.done = true;            // already a ragdoll (hit, push, trigger)
                else if (b.kind == 2) b.done = DvRagdoll(c, "at once");
                else {
                    if (b.kind == 3 && (int)(now - b.at) >= 0) { b.done = DvRagdoll(c, "random moment"); if (b.done) ++g_dvRandom; }
                    if (!b.done && *(volatile DWORD*)(c + 0x234) && now - b.born > 250) {   // touching a wall / object?
                        float n[4] = { 0, 0, 0, 0 };
                        char hit = ((char (__cdecl*)(DWORD, float*))0x5420B0)(c, n);
                        // v1.113: 3 frames in a row (a single brush against stairs / the floor edge kept turning
                        // death poses into ragdolls)
                        if (hit && n[1] < 0.6f && n[1] > -0.6f) { if (++b.touch >= 3) { b.done = DvRagdoll(c, "touching a wall / object"); if (b.done) ++g_dvWall; } }
                        else b.touch = 0;
                    }
                    if (now - b.born > 12000) b.done = true;
                }
            }
        } __except (1) { drop = true; }
        if (drop || (b.done && now - b.born > 15000)) { g_dv[i] = g_dv[--g_dvN]; continue; }
        ++i;
    }
}
// v1.76 ragdoll limit fixes (notes\RAGDOLL_SLOTS_RELOCATION_2026-11-25.md - moving the 3-slot array = ~363 sites, not
// done): (1) no "2 new ragdolls per frame" limit (0x552018 cmp eax, 1 -> 0x7F); (2) a body that missed a slot (+0x664
// 0x80000) gets one as soon as a slot frees up; (3) a still-twitching ragdoll is fixed after 5 s instead of 10 (the
// settle compare 0x552F91 reads our float, not the shared 10.0 at 0x5F5300). [Gore] RagdollFixes=1.
static int g_ragFixes = 1; static float g_ragSettle = 5.0f; static int g_ragRetried = 0;
static void RagdollRetryTick()
{
    if (!g_ragFixes) return;
    static DWORD last = 0; DWORD now = GetTickCount();
    if (now - last < 250) return; last = now;
    __try {
        int busy = 0; for (int s = 0; s < 3; ++s) if (*(volatile DWORD*)(0x10FE938 + s * 0x730)) ++busy;
        if (busy >= 3) return;
        for (int i = 0; i < 64; ++i) {
            DWORD c = 0x6285A0 + i * 0x668;
            if (*(volatile DWORD*)c != 0x5FF528) continue;
            DWORD fl = *(volatile DWORD*)(c + 0x664);
            if (!(fl & 0x80000) || (fl & 0x20000) || *(volatile int*)(c + 0x294) != -1) continue;
            char ok = ((char (__cdecl*)(DWORD, int, int))0x552010)(c, 1, -1);
            if (ok) { *(volatile DWORD*)(c + 0x664) &= ~0x80000u; if (g_ragRetried++ < 20) Log("ragdoll: corpse %08X got a slot late (it had missed one)", c); }
            return;                                                      // one per check
        }
    } __except (1) {}
}
// v1.99 (PC rig): [Developer] FetchEnemyKey - the nearest living man is put 1 m in front of Frank, his back to him,
// for a few frames (same 3 position copies as the teleport), so the rig can grab a human shield and test
// environment kills (tiki torch / meat hook) without walking to anyone. PC rig only (no menu row).
static int g_fetchVk = 0;
static void FetchEnemyTick()
{
    static DWORD obj = 0; static int frames = 0; static bool was = false;
    if (!g_fetchVk) return;
    bool k = (GetAsyncKeyState(g_fetchVk) & 0x8000) != 0;
    __try {
        DWORD pl = *(volatile DWORD*)0x6B70FC; if (!pl) { obj = 0; frames = 0; was = k; return; }
        if (k && !was) {
            float pp[3] = { *(volatile float*)(pl + 0x1C), *(volatile float*)(pl + 0x20), *(volatile float*)(pl + 0x24) };
            DWORD best = 0; float bd = 1e9f;
            int guard = 0;   // v1.99c: the character list (as the pistol mode) - the object table missed Zoo thugs
            for (DWORD o = *(volatile DWORD*)0x6CD870; o && o != 0x6CD638 && guard < 300; o = *(volatile DWORD*)(o + 0x238), ++guard) {
                if (o == pl || *(volatile int*)(o + 0x10) != 0 || *(volatile int*)(o + 0xDC) == 4) continue;
                if (*(volatile DWORD*)(o + 0xB08) & 0x100000) continue;          // dead
                float dx = *(volatile float*)(o + 0x1C) - pp[0], dy = *(volatile float*)(o + 0x20) - pp[1], dz = *(volatile float*)(o + 0x24) - pp[2];
                float d = dx * dx + dy * dy + dz * dz; if (d < bd) { bd = d; best = o; }
            }
            if (best) {   // v1.99b: a moved man stood frozen and could not be grabbed -> move FRANK 0.8 m behind him instead
                const volatile float* em = (const volatile float*)(best + 0x28);
                float fx = em[6], fz = em[8], l = sqrtf(fx * fx + fz * fz); if (l < 0.01f) { fx = 0; fz = 1; l = 1; }
                g_tpPos[0] = *(volatile float*)(best + 0x1C) - fx / l * 0.8f; g_tpPos[1] = *(volatile float*)(best + 0x20);
                g_tpPos[2] = *(volatile float*)(best + 0x24) - fz / l * 0.8f;
                for (int i = 0; i < 9; ++i) g_tpRot[i] = em[i];
                g_tpFrames = 6; g_tpDirty = true;
                Log("fetch enemy: player moved behind %08X (%.1f m away, at %.2f %.2f %.2f)", best, sqrtf(bd), g_tpPos[0], g_tpPos[1], g_tpPos[2]);
            }
            else Log("fetch enemy: nobody alive found");
        }
        was = k;
    } __except (1) { obj = 0; frames = 0; Log("fetch enemy: write failed"); }
}
static void ChipperTick();   // v1.101 (wood chipper, below)
static void DestroyLogInstall();
static void KillTestTick()
{
    FetchEnemyTick();                                                // v1.99 rig
    if (g_loadPosVk) {
        static bool lw = false; bool lk = (GetAsyncKeyState(g_loadPosVk) & 0x8000) != 0;
        if (lk && !lw) LoadPosition();
        lw = lk;
    }
    if (!g_killTestVk) return;
    static bool was = false;
    bool k = (GetAsyncKeyState(g_killTestVk) & 0x8000) != 0;
    if (k && !was) {
        __try {
            DWORD pl = *(volatile DWORD*)0x6B70FC; if (!pl) { was = k; return; }
            float pp[3] = { *(volatile float*)(pl + 0x1C), *(volatile float*)(pl + 0x20), *(volatile float*)(pl + 0x24) };
            DWORD best = 0; float bd = 1e9f;
            for (int i = 0; i < 0x800; ++i) {
                DWORD o = *(volatile DWORD*)(0x76DAE8 + i * 4);
                if (!o || o == pl || *(volatile int*)(o + 0x10) != 0) continue;            // type 0 = entity
                if (*(volatile float*)(o + 0x288) <= 0) continue;                         // alive
                float dx = *(volatile float*)(o + 0x1C) - pp[0], dy = *(volatile float*)(o + 0x20) - pp[1], dz = *(volatile float*)(o + 0x24) - pp[2];
                float d = dx * dx + dy * dy + dz * dz;
                if (d < bd) { bd = d; best = o; }
            }
            {   // v1.99c: the man in Frank's hands first (shield / interrogation victim, +0x878)
                int sh = *(volatile int*)(pl + 0x878); DWORD so = sh && sh != -1 ? ((DWORD (__cdecl*)(int))0x4A8D20)(sh) : 0;
                if (so && so != pl && *(volatile int*)(so + 0x10) == 0) { best = so; bd = 0; }
            }
            if (best) {
                Log("kill test: entity %08X at %.2f %.2f %.2f (%.1f m), health %.1f", best, *(volatile float*)(best + 0x1C),
                    *(volatile float*)(best + 0x20), *(volatile float*)(best + 0x24), sqrtf(bd), *(volatile float*)(best + 0x288));
                float dmg = 5000.0f;
                DWORD r = ((DWORD (__cdecl*)(DWORD, float, DWORD, DWORD, DWORD, DWORD, DWORD))0x420BB0)(
                    best, dmg, 0, *(volatile DWORD*)(pl + 0x14), 0, 0, 0);
                Log("kill test: damage -> %u, health now %.1f", r, *(volatile float*)(best + 0x288));
            } else Log("kill test: no living enemy found");
        } __except (1) { Log("kill test: raised an exception"); }
    }
    was = k;
}
// ---- v1.77 (user, Nov 25: "that reticle looks like the early reticle in the beta footage"): [Beta] Reticle2004 -
// the cut pistol-slaughter crosshair slaughter_ret.tga (mini.vpp always_loaded, handle [0x620700], today only the
// menu cursor) as the normal aiming crosshair. weapons.tbl "$Reticle Bitmap:" / "$Locked Reticle Bitmap:" are loaded
// by 0x4FF63B into the weapon records (base 0x8017C8, 0x1D0 each, count [0x8017B8]) at +0x70 / +0x74. Weapons with
// the plain circle ret_main.tga (the most common +0x70) and the over-an-enemy ret_set.tga (most common +0x74) get the
// 2004 picture; melee X / turret circles stay. Off again = the saved handles go back.
static int g_reticle2004 = 0; static float g_retHybridScale = 1.0f;   // v1.89: [Beta] Reticle2004RingSize
static float g_retTickLen = 1.4f;                                   // v1.96: [Beta] Reticle2004TickLength
static float g_retTickOut = 6.0f;                                   // v1.110: [Beta] Reticle2004TickOut (texels of 32)
static int g_retMain = -1, g_retSet = -1, g_retApplied = 0;
static void PsCall(DWORD at, void* fn);
static int RetMode(int off)
{
    int n = *(volatile int*)0x8017B8; if (n <= 0 || n > 64) return -1;
    int best = -1, bestC = 0;
    for (int i = 0; i < n; ++i) {
        int v = *(volatile int*)(0x8017C8 + i * 0x1D0 + off); if (v < 0) continue;
        int c = 0; for (int k = 0; k < n; ++k) if (*(volatile int*)(0x8017C8 + k * 0x1D0 + off) == v) ++c;
        if (c > bestC) { bestC = c; best = v; }
    }
    return best;
}
// v1.89 (user, Nov 25: shotguns are the only guns that get it; the 2004 footage shows "a hybrid of the normal
// crosshair and the circle without the 4 ticks", the ticks stay put while the normal crosshair moves): the reticle
// draw 0x4C5C80 has TWO kinds. Weapon reticle type ([weapon def +4]+0x64) 0 / 1 = the normal 4 BARS
// (reticle_hor_bar / reticle_vert_bar, [0x667384] / [0x667388], spread [0x7D110C] grows when firing, 0x4C6922..
// 0x4C6AA7); others (the shotguns) = the weapons.tbl picture ret_main.tga, which Reticle2004 swaps. [Beta]
// Reticle2004Hybrid=1: with Reticle2004 on, the bar guns keep their moving bars and also get the slaughter_ret
// ring WITHOUT its 4 ticks (drawn in 7 pieces around them) - after the last bar (call at 0x4C6AA2), centre =
// EBX (x) / EBP (y) of the bar code, bar thickness [0x7D1100].
static int g_retHybrid = 3, g_retHybLog = 0; static DWORD g_barTarget = 0x510C20, g_barRet = 0;   // v1.93: 1 = circle + dot, 2 = v1.89 ring, 3 = shotgun picture + moving ticks (v1.108 default), 0 = off
static int g_barArg[4][4]; static DWORD g_barSeen = 0;   // v1.109: the bars the game was about to draw (x, y, w, h)
static float g_retCx = 0, g_retCy = 0;                    // v1.111: the crosshair centre (last frame)
// v1.111: the shotgun's 2004 picture, whole, the way the game draws it for the shotguns (0x4C6B41: one draw at the
// bitmap's size) - called just before the game's first bar draw, so the bars (the retail ticks) end up on top
// v1.120 (user, Nov 29, mock-up C: "the normal final game ticks and a small circle with a white dot in the middle"):
// Reticle2004BarLook=3 = a thin ring whose edge touches the inner ends of the ticks at rest (9 px at 800 high, scaled)
// + a solid white centre dot, drawn under the game's own 4 moving bars, which keep their retail look and alpha.
// Ring and dot are built from small squares of slaughter_ret's solid centre texel (15..16), so they stay crisp.
static int g_retRingLog = 0;
static float g_retRingBright = 1.0f;   // v1.125: [Beta] Reticle2004RingBrightness (1.0 = as strong as the ticks)
static void RetRingDot(const DWORD* sp)
{
    int tex = *(volatile int*)0x66738C; if (tex == -1 || !tex) return;
    int SH = *(volatile int*)0x913254; if (SH <= 0) return;
    float k = SH / 800.0f; if (k < 0.6f) k = 0.6f;
    float r = 9.0f * k * g_retHybridScale;
    int lw = (int)(1.5f * k + 0.5f); if (lw < 1) lw = 1;
    int dot = (int)(2.6f * k + 0.5f); if (dot < 2) dot = 2;
    int bA = *(volatile int*)0x6766D4, bB = *(volatile int*)0x6766D8;
    typedef void (__cdecl* Pic_t)(int, int, int, int, int, int, int, int, int, int, int, int, int, int);
    BYTE aOld = *(volatile BYTE*)0x91327F;
    // v1.122 (user: "the circle and dot need to be a bit brighter"): full alpha (was the bars' alpha x 2) and every
    // piece drawn twice (the texel itself is not fully opaque)
    *(volatile BYTE*)0x91327F = 255;
    // v1.124 (Deck 1.122: ring + dot still faded): drawn with the TICK's own texture (the bar the game is about to
    // draw, sp[1]), its middle texels - the same solid white the ticks are - instead of slaughter_ret's centre texel
    int u0 = 15, v0 = 15, u1 = 16, v1 = 16;
    if (sp) {
        int bt = (int)sp[1];
        if (bt > 0 && bt < 0x4000) {
            int w = 0, h = 0;
            if (DWORD rec = *(volatile DWORD*)(0x83C3D8 + bt * 0x2C)) { w = *(volatile WORD*)(rec + 4); h = *(volatile WORD*)(rec + 6); }
            if (w > 0 && h > 0 && w <= 512 && h <= 512) {
                tex = bt; u0 = w / 2 - (w > 2 ? 1 : 0); u1 = w / 2 + 1; v0 = h / 2 - (h > 2 ? 1 : 0); v1 = h / 2 + 1;
                if (u1 > w) u1 = w; if (v1 > h) v1 = h;
            }
        }
    }
    // v1.125 (Deck 1.124: "way too bright and pixelated" - 2 px squares at full alpha, twice): every pixel of the ring
    // is drawn ONCE, 1 px wide with a smooth edge (alpha = how much of the pixel the 1.2 px line covers), at the
    // ticks' own strength; the dot is a small smooth disc a little stronger than the ticks
    (void)lw; (void)dot;
    float hw = 0.6f * k, rd = 1.3f * k;
    float ringA = (float)aOld * g_retRingBright, dotA = (float)aOld * 1.5f * g_retRingBright;
    int R = (int)(r + hw + 2.0f);
    int x0 = (int)floorf(g_retCx) - R, y0 = (int)floorf(g_retCy) - R;
    for (int iy = y0; iy <= y0 + 2 * R + 1; ++iy)
        for (int ix = x0; ix <= x0 + 2 * R + 1; ++ix) {
            float dx = ix + 0.5f - g_retCx, dy = iy + 0.5f - g_retCy, d = sqrtf(dx * dx + dy * dy);
            float cr = hw + 0.5f - fabsf(d - r); if (cr < 0) cr = 0; if (cr > 1) cr = 1;
            float cd = rd + 0.5f - d; if (cd < 0) cd = 0; if (cd > 1) cd = 1;
            float a = fmaxf(cr * ringA, cd * dotA);
            if (a < 6.0f) continue;
            *(volatile BYTE*)0x91327F = (BYTE)(a > 255.0f ? 255 : (int)a);
            ((Pic_t)0x510C20)(tex, ix, iy, 1, 1, u0, v0, u1, v1, 0, 0, bA, bB, 0);
        }
    *(volatile BYTE*)0x91327F = aOld;                                         // the ticks keep the game's own alpha
    if (g_retRingLog < 3 && sp) {
        ++g_retRingLog;
        Log("reticle: ring %.1f px + dot %d at %.0f,%.0f (screen height %d), texture %d texels %d,%d-%d,%d; bar args %d %d %d %d %d",
            r, dot, g_retCx, g_retCy, SH, tex, u0, v0, u1, v1, (int)sp[1], (int)sp[2], (int)sp[3], (int)sp[4], (int)sp[5]);
    }
}
static void __cdecl RetPicture(const DWORD* sp)
{
    if (!g_reticle2004 || g_retCx <= 0) return;
    if (g_retHybrid == 3) { __try { RetRingDot(sp); } __except (1) {} return; }
    if (g_retHybrid != 4) return;                 // v1.120: 4 = the v1.111 shotgun picture (was 3)
    __try {
        int tex = *(volatile int*)0x66738C; if (tex == -1 || !tex) return;
        int w = 32, h = 32;
        if (DWORD rec = *(volatile DWORD*)(0x83C3D8 + tex * 0x2C)) { w = *(volatile WORD*)(rec + 4); h = *(volatile WORD*)(rec + 6); }
        if (w <= 0 || w > 512) w = 32; if (h <= 0 || h > 512) h = 32;
        float Dw = w * g_retHybridScale, Dh = h * g_retHybridScale;
        int bA = *(volatile int*)0x6766D4, bB = *(volatile int*)0x6766D8;
        // the bar guns' alpha is HALVED by the game (0x4C686E sar), the shotgun picture's is not
        BYTE aOld = *(volatile BYTE*)0x91327F; *(volatile BYTE*)0x91327F = (BYTE)(aOld * 2 > 255 ? 255 : aOld * 2);
        typedef void (__cdecl* Pic_t)(int, int, int, int, int, int, int, int, int, int, int, int, int, int);
        ((Pic_t)0x510C20)(tex, (int)(g_retCx - Dw * 0.5f), (int)(g_retCy - Dh * 0.5f), (int)Dw, (int)Dh, 0, 0, w, h, 0, 0, bA, bB, 0);
        // v1.112 (2004 footage: IGN Aug 2004 rifle, dev quickKill video pistol - the 4 ticks are BRIGHT white; the PC
        // game halves their alpha): the alpha stays doubled for the bars drawn right after (the game sets it again
        // next frame)
        (void)aOld;
    } __except (1) {}
}
static void __cdecl RetHybrid(int bx, int by, DWORD frame)   // v1.109: frame = the reticle code's stack frame
{
    if (!g_reticle2004 || !g_retHybrid) return;
    __try {
        int tex = *(volatile int*)0x66738C; if (tex == -1 || !tex) return;
        int SH = *(volatile int*)0x913254; if (SH <= 0) return;
        float k = SH / 480.0f; if (k < 1.0f) k = 1.0f;
        float t = (float)*(volatile int*)0x7D1100, D = 32.0f * k * g_retHybridScale;
        float cx = bx + t * 0.5f, cy = by - t * 0.5f, x0 = cx - D * 0.5f, y0 = cy - D * 0.5f;
        static const int piece[7][4] = { { 0, 0, 13, 13 }, { 19, 0, 32, 13 }, { 0, 19, 13, 32 }, { 19, 19, 32, 32 },
                                         { 13, 8, 19, 24 }, { 8, 13, 13, 19 }, { 19, 13, 24, 19 } };   // texels of 32
        typedef void (__cdecl* Pic_t)(int, int, int, int, int, int, int, int, int, int, int, int, int, int);
        int bA = *(volatile int*)0x6766D4, bB = *(volatile int*)0x6766D8;
        // v1.93 (user, Nov 26, clearest 2004 screen: "the circle with a dot in the middle. Plus the 4 ticks that function
        // like the final game"): Reticle2004Hybrid=1 = the game's plain circle ret_main.tga (28 px, the shotgun circle;
        // original handle g_retMain, as Reticle2004 swaps the weapon records) at its natural size like the bars, plus a
        // small dot = slaughter_ret's centre texels 15..17. 2 = the v1.89 ring (slaughter_ret without its ticks).
        // v1.108 (user, Nov 26, with a picture of the shotgun's 2004 crosshair: "I like the look of this crosshair but
        // if the nonshotgun ticks can be placed on it"): Reticle2004Hybrid=3 = that same picture (slaughter_ret) the way
        // the game draws it for the shotguns (0x4C6B41: ONE draw at the bitmap's own pixel size, record [0x83C3D8 +
        // h * 0x2C] +4 / +6) - the 1.89 ring (mode 2) was scaled to the screen height and drawn twice - minus its 4
        // fixed white ticks (texels 13..19 x 0..8 etc.); the moving bars are the ticks.
        if (g_retHybrid == 3 || g_retHybrid == 4) {   // v1.120: 3 = ring + dot, 4 = the v1.111 shotgun picture
            // v1.111 (user: "like the shotgun crosshair with the retail non-shotgun crosshair ticks on top of it so they
            // extend out while in rapid fire and close in when zoomed"): the picture is drawn BEFORE the game's bars
            // (RetPicture, from the first bar draw) and the bars stay the game's own - this only keeps the centre.
            g_retCx = cx; g_retCy = cy;
            if (g_retHybLog++ < 2) Log("reticle: shotgun 2004 picture under the game's own ticks at %.0f,%.0f", cx, cy);
            return;
        }
        if (g_retHybrid == 1) {
            if (g_retMain < 0) return;
            float S = 28.0f * g_retHybridScale; int dot = (int)(S / 7.0f + 0.5f); if (dot < 3) dot = 3;
            ((Pic_t)0x510C20)(g_retMain, (int)(cx - S * 0.5f), (int)(cy - S * 0.5f), (int)S, (int)S, 0, 0, 28, 28, 0, 0, bA, bB, 0);
            // v1.96 (user: "there is a dot in the center of the circle" - ours hardly showed): the solid centre of
            // slaughter_ret (texels 15..16), drawn 3 times so it is opaque
            for (int t = 0; t < 3; ++t)
                ((Pic_t)0x510C20)(tex, (int)cx - dot / 2, (int)cy - dot / 2, dot, dot, 15, 15, 16, 16, 0, 0, bA, bB, 0);
            if (g_retHybLog++ < 2) Log("reticle: hybrid circle + dot at %.0f,%.0f size %.0f, dot %d (ret_main %d)", cx, cy, S, dot, g_retMain);
            return;
        }
        for (int i = 0; i < 14; ++i) {                                // drawn twice: the ring is the faint part of slaughter_ret
            const int* p = piece[i % 7];
            int px0 = (int)(x0 + D * p[0] / 32.0f), py0 = (int)(y0 + D * p[1] / 32.0f);
            int px1 = (int)(x0 + D * p[2] / 32.0f), py1 = (int)(y0 + D * p[3] / 32.0f);
            ((Pic_t)0x510C20)(tex, px0, py0, px1 - px0, py1 - py0, p[0], p[1], p[2], p[3], 0, 0, bA, bB, 0);   // raw: the chained wrapper halved it
        }
        if (g_retHybLog++ < 2) Log("reticle: hybrid ring at %.0f,%.0f size %.0f (bars %d,%d, thickness %.0f)", cx, cy, D, bx, by, t);
    } __except (1) {}
}
// v1.109: with Reticle2004BarLook=3 the game's 4 bars are not drawn (the picture's own ticks are) - the caller cleans
// the arguments, so a skipped call is just a return
static int g_barHide = 0; static DWORD g_barTgtA = 0x510C80, g_barTgtB = 0x510C20;
// where the game was about to draw each bar (args 1..4 = x, y, w, h) - the picture's ticks follow them
static void __cdecl BarRec(DWORD* sp)                    // sp[0] = return address, sp[1..] = the draw's arguments
{
    int k = sp[0] == 0x4C69CF ? 0 : sp[0] == 0x4C6A18 ? 1 : sp[0] == 0x4C6A63 ? 2 : -1;
    if (k < 0) return;
    for (int i = 0; i < 4; ++i) g_barArg[k][i] = (int)sp[2 + i];
    g_barSeen |= 1u << k;
}
static __declspec(naked) void Stub_BarSkipA()
{
    __asm {
        cmp  g_barHide, 0
        jne  skip
        cmp  dword ptr [esp], 0x4C69CF          // v1.111: the first bar of the frame - the picture goes under it
        jne  go
        pushad
        lea  eax, [esp + 32]                    // v1.120: the bar draw's stack (return address, args)
        push eax
        call RetPicture
        add  esp, 4
        popad
    go:
        jmp  dword ptr [g_barTgtA]
    skip:
        mov  eax, esp
        push eax
        call BarRec
        add  esp, 4
        ret
    }
}
static __declspec(naked) void Stub_BarSkipB()
{
    __asm {
        cmp  g_barHide, 0
        jne  skip
        jmp  dword ptr [g_barTgtB]
    skip:
        mov  eax, esp
        push eax
        call BarRec
        add  esp, 4
        ret
    }
}
static __declspec(naked) void Stub_BarLast()
{
    __asm {
        pop  eax
        mov  g_barRet, eax
        cmp  g_barHide, 0
        jne  nobar
        call dword ptr [g_barTarget]
    nobar:
        lea  ecx, [esp + 0x4C]                  // v1.109: the caller's frame (it cleans 0x4C after this call)
        push eax
        push ecx
        push ebp
        push ebx
        call RetHybrid
        add  esp, 12
        pop  eax
        jmp  dword ptr [g_barRet]
    }
}
static void RetInstallHybrid()
{
    static bool done = false; if (done) return; done = true;
    BYTE* p = (BYTE*)0x4C6AA2;
    if (p[0] != 0xE8) { Log("reticle: hybrid - bar draw 0x4C6AA2 not as expected"); return; }
    g_barTarget = 0x4C6AA7 + *(int*)(p + 1);
    PsCall(0x4C6AA2, (void*)Stub_BarLast);
    // v1.109: the other 3 bar draws
    BYTE* a1 = (BYTE*)0x4C69CA; BYTE* a2 = (BYTE*)0x4C6A13; BYTE* a3 = (BYTE*)0x4C6A5E;
    if (a1[0] == 0xE8 && a2[0] == 0xE8 && a3[0] == 0xE8) {
        g_barTgtA = 0x4C69CF + *(int*)(a1 + 1); g_barTgtB = 0x4C6A18 + *(int*)(a2 + 1);
        DWORD t3 = 0x4C6A63 + *(int*)(a3 + 1);
        if (t3 == g_barTgtA) { PsCall(0x4C69CA, (void*)Stub_BarSkipA); PsCall(0x4C6A13, (void*)Stub_BarSkipB); PsCall(0x4C6A5E, (void*)Stub_BarSkipA);
                               Log("reticle: bar draws can be hidden (%08X / %08X)", g_barTgtA, g_barTgtB); }
        else Log("reticle: bar draws differ (%08X / %08X / %08X) - bars stay", g_barTgtA, g_barTgtB, t3);
    } else Log("reticle: bar draws not as expected - bars stay");
    Log("reticle: hybrid ring installed (bar draw -> %08X)", g_barTarget);
}
// v1.96 (user: the 2004 ticks "are a little longer"): the 4 moving ticks are reticle_hor_bar / reticle_vert_bar
// ([0x667384] / [0x667388]); their size comes from the bitmap record (0x50BEB0: record = [0x83C3D8 + handle *
// 0x2C], +4 width, +6 height, words) and the cached [0x7D1104] (length) / [0x7D1100] (thickness) from level start
// (0x4B931A). While Reticle2004Hybrid=1 is on, the LENGTH (hor bar width, vert bar height, [0x7D1104]) is
// multiplied by [Beta] Reticle2004TickLength (the picture is stretched, positions follow); restored when off.
static void RetTickLength(bool on)
{
    static int hH = -1, hV = -1; static WORD oW = 0, oH = 0; static int oLen = 0;
    __try {
        int ih = *(volatile int*)0x667384, iv = *(volatile int*)0x667388;
        if (ih < 0 || iv < 0 || ih > 20000 || iv > 20000) return;
        DWORD rh = *(volatile DWORD*)(0x83C3D8 + ih * 0x2C), rv = *(volatile DWORD*)(0x83C3D8 + iv * 0x2C);
        if (!rh || !rv) return;
        if (hH != ih || hV != iv) { hH = ih; hV = iv; oW = *(volatile WORD*)(rh + 4); oH = *(volatile WORD*)(rv + 6); oLen = *(volatile int*)0x7D1104; }
        WORD wantW = on ? (WORD)(oW * g_retTickLen + 0.5f) : oW, wantH = on ? (WORD)(oH * g_retTickLen + 0.5f) : oH;
        int wantL = on ? (int)(oLen * g_retTickLen + 0.5f) : oLen;
        if (*(volatile WORD*)(rh + 4) != wantW || *(volatile WORD*)(rv + 6) != wantH || *(volatile int*)0x7D1104 != wantL) {
            *(volatile WORD*)(rh + 4) = wantW; *(volatile WORD*)(rv + 6) = wantH; *(volatile int*)0x7D1104 = wantL;
            Log("reticle: tick length %s (bar %d x %d, vert height %d)", on ? "longer" : "game size", wantW, *(volatile WORD*)(rh + 6), wantH);
        }
    } __except (1) {}
}
static void Reticle2004Tick()
{
    static DWORD last = 0; DWORD now = GetTickCount();
    if (now - last < 500) return; last = now;
    if (g_reticle2004 && g_retHybrid) RetInstallHybrid();           // v1.89
    RetTickLength(g_reticle2004 && g_retHybrid == 1 && g_retTickLen != 1.0f);   // v1.96 (v1.109: not for 3 - its own ticks)
    g_barHide = 0;                                                   // v1.109 hid the bars in mode 3; v1.111 shows the game's own again
    __try {
        int n = *(volatile int*)0x8017B8, sl = *(volatile int*)0x620700;
        if (n <= 0 || n > 64 || sl < 0) return;
        if (g_retMain < 0) { g_retMain = RetMode(0x70); g_retSet = RetMode(0x74);
                             if (g_retMain >= 0) Log("reticle: weapons %d, ret_main %d, ret_set %d, 2004 reticle %d", n, g_retMain, g_retSet, sl); }
        if (g_retMain < 0 || g_retMain == sl) return;
        int want = g_reticle2004 ? 1 : 0, changed = 0;
        for (int i = 0; i < n; ++i) {
            volatile int* m = (volatile int*)(0x8017C8 + i * 0x1D0 + 0x70); volatile int* s = m + 1;
            if (want) { if (*m == g_retMain) { *m = sl; ++changed; } if (g_retSet >= 0 && *s == g_retSet) { *s = sl; ++changed; } }
            else      { if (*m == sl) { *m = g_retMain; ++changed; } if (g_retSet >= 0 && *s == sl) { *s = g_retSet; ++changed; } }
        }
        if (changed && want != g_retApplied) Log("reticle: 2004 crosshair %s (%d entries)", want ? "on" : "off", changed);
        g_retApplied = want;
    } __except (1) {}
}
// ---- v1.78 TEST (user, Nov 25): PISTOL SLAUGHTER "lite" - the cut 2004 dual-pistol Slaughter Mode rebuilt from
// what is left in pun.exe (notes/RESEARCH_PISTOL_SLAUGHTER_2_2026-11-25.md). [Developer] PistolSlaughterKey toggles:
// player record ctl = *(0x7CF804): +0x1F3 = slaughter flag (0x501E50 then aims each hand's bullet straight at its
// slot target, no ammo used), slots right +0x558 / left +0x548 (handles, -1 none) filled by 0x4C6BB0(ctl, hand),
// cleared by 0x4C5690(ctl, hand); meter +0x168C kept up (the slaughter player update ends the mode below 0.4).
// Code switched while on: 0x4C2C81 je -> jmp (trigger fires the guns, not the knife controller 0x4BE9D0);
// 0x4C5C71 jne (HUD skipped in slaughter) -> NOPs, so the dead per-hand reticles (left one red) draw again.
// B&W byte 0x70E231, time scale 0x6769FC (> 1 = slower).
static int g_psVk = 0, g_psOn = 0; static float g_psSlow = 1.6f; static DWORD g_psNextPick = 0;
static DWORD g_psOffT = 0;                                       // v1.95: when the pistol mode last ended
static int g_psSusp = 0; static DWORD g_psSuspT = 0;             // v1.96: mode paused for a quick kill
static int g_psBeta = 0, g_psFromButton = 0, g_psNoPick = 0;   // v1.86 dev: [Developer] PistolSlaughterNoPick (idle reticle test)          // v1.82: [Beta] PistolSlaughter2004 / started by the Slaughter button
static BYTE g_psHudOrig[6];
static void PsWrite(DWORD at, const void* b, int n)
{
    DWORD old; VirtualProtect((void*)at, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void*)at, b, n); VirtualProtect((void*)at, n, old, &old);
}
// v1.79: ARMS - 0x4B8720 (its only caller 0x4BB96F is skipped in slaughter): AL = right-arm on, ECX = right-arm
// direction, stack (ctl, left-arm direction, left-arm on). Directions are in Frank's LOCAL space: world direction
// turned by the character matrix ch+0x28 (rows, 0x5239B0 = the same transform the game uses). Writes back clamped
// directions. Character ch = 0x4167C0(ctl+0x2C); target object = 0x4A8D20(slot handle), position +0x1C.
static void PsArmCall(DWORD ctl, float* r, float* l, int rOn, int lOn)
{
    __asm {
        push lOn
        push l
        push ctl
        mov  ecx, r
        mov  eax, rOn
        mov  edx, 0x4B8720
        call edx
        add  esp, 12
    }
}
static bool PsTargetDir(DWORD ch, int handle, float* out)
{
    if (handle == -1) return false;
    DWORD o = ((DWORD (__cdecl*)(int))0x4A8D20)(handle); if (!o) return false;
    float w[3] = { *(volatile float*)(o + 0x1C) - *(volatile float*)(ch + 0x1C),
                   *(volatile float*)(o + 0x20) + 1.2f - (*(volatile float*)(ch + 0x20) + 1.4f),
                   *(volatile float*)(o + 0x24) - *(volatile float*)(ch + 0x24) };
    float len = sqrtf(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]); if (len < 0.01f) return false;
    for (int k = 0; k < 3; ++k) w[k] /= len;
    const volatile float* m = (const volatile float*)(ch + 0x28);
    for (int r = 0; r < 3; ++r) out[r] = w[0] * m[r * 3] + w[1] * m[r * 3 + 1] + w[2] * m[r * 3 + 2];
    // v1.87 (Deck: "if Punisher is turned towards the camera his arms bend backwards"): no arm aim at a man behind
    // Frank (more than ~95 degrees off his front) - that arm stays in the game's pose until the body has turned.
    if (out[2] < -0.08f) return false;
    return true;
}
static int g_psArmLogs = 0, g_psArmTestR = 999, g_psArmTestL = 999;
static void PsArms(DWORD ctl)
{
    DWORD ch = ((DWORD (__cdecl*)(DWORD))0x4167C0)(*(volatile DWORD*)(ctl + 0x2C)); if (!ch) return;
    float r[3] = { 0, 0, 1 }, l[3] = { 0, 0, 1 };
    int rOn = PsTargetDir(ch, *(volatile int*)(ctl + 0x558), r) ? 1 : 0;
    int lOn = PsTargetDir(ch, *(volatile int*)(ctl + 0x548), l) ? 1 : 0;
    // v1.90 dev (aim pose mock-up): [Developer] PistolSlaughterArmTest = right-arm yaw in degrees (- = to Frank's
    // left, i.e. across the body; 999 = off), PistolSlaughterArmTestL = same for the left arm. Re-read every 0.5 s.
    {
        static DWORD t = 0; static int a = 999, b = 999; DWORD now = GetTickCount();
        if (now - t > 500) { t = now; char di[MAX_PATH]; snprintf(di, MAX_PATH, "%s\\ExtendedCut.ini", g_dir);
                             a =GetPrivateProfileIntA("Developer", "PistolSlaughterArmTest", 999, di);
                             b = GetPrivateProfileIntA("Developer", "PistolSlaughterArmTestL", 999, di); }
        g_psArmTestR = a; g_psArmTestL = b;
        if (a != 999) { float q = a * 0.0174533f; r[0] = sinf(q); r[1] = 0; r[2] = cosf(q); rOn = 1; }
        if (b != 999) { float q = b * 0.0174533f; l[0] = sinf(q); l[1] = 0; l[2] = cosf(q); lOn = 1; }
        static int la = 1000; if ((a != 999 || b != 999) && a != la) { la = a; Log("pistol slaughter: ARM TEST right %d left %d deg", a, b); }
    }
    if (!rOn && !lOn) return;
    if (g_psArmLogs < 6) { ++g_psArmLogs; Log("pistol slaughter: arms right %d (%.2f %.2f %.2f) left %d (%.2f %.2f %.2f)", rOn, r[0], r[1], r[2], lOn, l[0], l[1], l[2]); }
    // the arm-aim blend weights (ch+0x57C right / +0x580 left) are only 1.0 for 2.5 s after a shot (0x4FEA54 /
    // 0x4FEA80) and ramp down inside 0x4B8720 - held at 1.0 while a hand has a target, so the arms stay on it
    if (rOn) *(volatile float*)(ch + 0x57C) = 1.0f;
    if (lOn) *(volatile float*)(ch + 0x580) = 1.0f;
    PsArmCall(ctl, r, l, rOn, lOn);
}
// v1.82: BODY - Frank turns toward his targets (the reel: he squares up between the two). The slaughter player update
// (0x4BB4B5..0x4BB5C9) faces the run direction while moving and otherwise KEEPS the character matrix ch+0x28 as it is
// (copied to 0x7D1068), so while standing we turn the matrix rows about the world up axis toward the middle of the
// two target directions, at most g_psTurn rad/s. Rows = local axes in world space (row 2 = forward, PsTargetDir).
// ch+0x29C..+0x2A4 = velocity.
static float g_psTurn = 6.0f;
static DWORD g_psBodyT = 0;
static bool PsWorldDir(DWORD ch, int handle, float* w)
{
    if (handle == -1) return false;
    DWORD o = ((DWORD (__cdecl*)(int))0x4A8D20)(handle); if (!o) return false;
    w[0] = *(volatile float*)(o + 0x1C) - *(volatile float*)(ch + 0x1C);
    w[1] = *(volatile float*)(o + 0x24) - *(volatile float*)(ch + 0x24);
    float len = sqrtf(w[0] * w[0] + w[1] * w[1]); if (len < 0.05f) return false;
    w[0] /= len; w[1] /= len; return true;
}
static void PsBody(DWORD ctl)
{
    DWORD now = GetTickCount(); float dt = g_psBodyT ? (now - g_psBodyT) / 1000.0f : 0.0f; g_psBodyT = now;
    if (dt > 0.1f) dt = 0.1f;
    DWORD ch = ((DWORD (__cdecl*)(DWORD))0x4167C0)(*(volatile DWORD*)(ctl + 0x2C)); if (!ch) return;
    float vx = *(volatile float*)(ch + 0x29C), vy = *(volatile float*)(ch + 0x2A0), vz = *(volatile float*)(ch + 0x2A4);
    if (vx * vx + vy * vy + vz * vz > 0.04f) return;                // running: the game faces the run direction
    float a[2], b[2]; bool ra = PsWorldDir(ch, *(volatile int*)(ctl + 0x558), a), lb = PsWorldDir(ch, *(volatile int*)(ctl + 0x548), b);
    if (!ra && !lb) return;
    float t[2] = { (ra ? a[0] : 0) + (lb ? b[0] : 0), (ra ? a[1] : 0) + (lb ? b[1] : 0) };
    if (t[0] * t[0] + t[1] * t[1] < 0.0001f) return;
    volatile float* m = (volatile float*)(ch + 0x28);
    float want = atan2f(t[0], t[1]), have = atan2f(m[6], m[8]);
    float d = want - have; while (d > 3.14159265f) d -= 6.2831853f; while (d < -3.14159265f) d += 6.2831853f;
    float step = g_psTurn * dt; if (d > step) d = step; if (d < -step) d = -step;
    if (fabsf(d) < 0.001f) return;
    float c = cosf(d), s = sinf(d);
    for (int r = 0; r < 3; ++r) {
        float x = m[r * 3], z = m[r * 3 + 2];
        m[r * 3] = x * c + z * s; m[r * 3 + 2] = -x * s + z * c;
    }
}
// v1.83: HEAD LOOK (the reel: Frank's head turns to the FARTHER of his two targets - user, Nov 25). Nothing in the
// game turns a head, so we wrap the pose builder 0x52CB20 (thiscall ECX = mesh, every build goes through its entry;
// 7 bytes push -1 / push 0x5EB2AE). After the game builds Frank's pose (mesh = ch+0x94), the "male-head" bone matrix
// (mesh+8, 0x30 per bone: 3 rows + position, model space; the face points along the bone's -row 2) is turned about
// the model up axis toward the target, at most +-70 degrees, smoothed (g_psHeadOff follows the wanted angle).
// Model -> world = rows of ch+0x28 (as HookBone).
static float g_psHeadOff = 0.0f; static DWORD g_psHeadT = 0; static int g_psHeadBone = -2; static DWORD g_psHeadSkel = 0;
static int g_psLook = -1;                                   // handle Frank looks at (set by PsPick)
static int g_psLookMode = 0;                                // v1.84: [Beta] PistolSlaughterLook 0 = chain, 1 = farther
// v1.90 (user, Nov 25: the cut skeleton.tbx state slaughter_aim_left = pnsh_sm_rarm_poseL.rfa, "kinda like this pose
// from the first teaser trailer" - right arm across the chest firing to Frank's left): CROSS-BODY AIM. Rig test
// (dev PistolSlaughterArmTest): the game's arm aim 0x4B8720 reaches out to each arm's own side but stops near
// straight ahead when the target is across the body. So after the pose is built (same hook as the head look) each
// arm that has a target is turned as ONE piece about its shoulder (the upperarm bone's position) so the line
// shoulder -> hand points at the man's chest: upperarm, foretwist, foretwist1, hand, fingers, thumb and the
// pistol / knife props of that side (model-space matrices mesh+8, 0x30 each: 3 rows + position; rows turned,
// positions turned about the shoulder; the SKIN array mesh+4 - same rows, position = model position minus the bind
// offset - gets the same turn, or only the guns move). At most g_psCrossMax rad, smoothed. [Beta] PistolSlaughterCrossAim=1.
static int g_psCross = 1; static float g_psCrossMax = 2.0f;
static DWORD g_psArmSkel = 0; static int g_psArmBones[2][12], g_psArmN[2];
static int g_psStraight = 1;                                      // v1.88 [Beta] PistolSlaughterStraightArms
// v1.91 (Deck: "at some points punishers arm goes through his body"): the wanted direction is limited in Frank's
// space - an arm may cross his front by at most g_psCrossLim degrees (right arm no further left than -65, left arm
// no further right than +65), and never point further back than 110 degrees to its own side.
// v1.91 (Deck: "in the reel ... his arms straight when he is targeting enemies even if he's walking unless he's
// slightly turned then he kinda bends his elbow"): STRAIGHT ELBOW - before the shoulder turn, the forearm chain
// (foretwist..props) is turned about the elbow (foretwist position) toward the upper arm's line: fully when the man
// is within 30 degrees of Frank's front, easing to half at 90 degrees (the reel's slight bend). Weight ramps in /
// out over 0.2 s. Part of [Beta] PistolSlaughterStraightArms.
static float g_psCrossLim = 10.0f, g_psSideLim = 120.0f, g_psElbowW[2] = { 0, 0 };   // v1.97: reach 95 -> 120 ([Beta] PistolSlaughterArmReach; the reel's late-game arms spread almost 180 apart)
//   // v1.94: no crossing (was 65), own side to 95 (the cut 45 / 90 arc poses)
static void QRot(const float* q, const float* v, float* o);
static void PsTurnChain(DWORD mats, DWORD skin, int side, int from, const float* Q, const float* J)
{
    for (int b = from; b < g_psArmN[side] * 2; ++b) {
        if (b >= g_psArmN[side] && b - g_psArmN[side] < from) continue;
        DWORD arr = b < g_psArmN[side] ? mats : skin; if (!arr) break;
        volatile float* m = (volatile float*)(arr + 0x30 * g_psArmBones[side][b % g_psArmN[side]]);
        for (int r = 0; r < 3; ++r) {
            float v[3] = { m[r * 3], m[r * 3 + 1], m[r * 3 + 2] }, o[3]; QRot(Q, v, o);
            m[r * 3] = o[0]; m[r * 3 + 1] = o[1]; m[r * 3 + 2] = o[2];
        }
        float pp[3] = { m[9] - J[0], m[10] - J[1], m[11] - J[2] }, o[3]; QRot(Q, pp, o);
        m[9] = J[0] + o[0]; m[10] = J[1] + o[1]; m[11] = J[2] + o[2];
    }
}
static bool QFromTo(const float* a, const float* b, float frac, float* q)   // unit a -> unit b, frac of the angle
{
    float ax[3] = { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
    float sn = sqrtf(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]), cs = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    if (sn < 1e-4f) return false;
    float h = atan2f(sn, cs) * frac * 0.5f, sh = sinf(h) / sn;
    q[0] = ax[0] * sh; q[1] = ax[1] * sh; q[2] = ax[2] * sh; q[3] = cosf(h); return true;
}
static float g_psArmQ[2][4] = { { 0, 0, 0, 1 }, { 0, 0, 0, 1 } };   // applied rotation (x y z w) per arm, smoothed
static void PsArmFind(DWORD skel)
{
    g_psArmSkel = skel; g_psArmN[0] = g_psArmN[1] = 0;
    int n = *(volatile int*)(skel + 0x48) + *(volatile int*)(skel + 0x4C); DWORD recs = *(volatile DWORD*)(skel + 0x50);
    if (!recs || n <= 0 || n > 200) return;
    static const char* parts[2][9] = {
        { "pnsh-r-upperarm", "pnsh-r-foretwist", "pnsh-r-foretwist1", "pnsh-r-hand", "pnsh-r-finger1", "pnsh-r-finger2",
          "pnsh-r-thumb1", "prop-pistol-righthand", "prop-knife-righthand" },
        { "pnsh-l-upperarm", "pnsh-l-foretwist", "pnsh-l-foretwist1", "pnsh-l-hand", "pnsh-l-finger1", "pnsh-l-finger2",
          "pnsh-l-thumb1", "prop-pistol-lefthand", "prop-knife-lefthand" } };
    for (int side = 0; side < 2; ++side)
        for (int k = 0; k < 9; ++k)
            for (int i = 0; i < n; ++i)
                if (!strcmp((const char*)(recs + 0x88 * i + 0x6C), parts[side][k])) {
                    if (k < 4 && g_psArmN[side] != k) break;         // the first 4 must all exist, in order
                    g_psArmBones[side][g_psArmN[side]++] = i; break;
                }
    Log("pistol slaughter: cross aim bones - right %d, left %d (skel %08X)", g_psArmN[0], g_psArmN[1], skel);
}
static void QRot(const float* q, const float* v, float* o)           // rotate v by unit quaternion q (x y z w)
{
    float tx = 2 * (q[1] * v[2] - q[2] * v[1]), ty = 2 * (q[2] * v[0] - q[0] * v[2]), tz = 2 * (q[0] * v[1] - q[1] * v[0]);
    o[0] = v[0] + q[3] * tx + (q[1] * tz - q[2] * ty);
    o[1] = v[1] + q[3] * ty + (q[2] * tx - q[0] * tz);
    o[2] = v[2] + q[3] * tz + (q[0] * ty - q[1] * tx);
}
// v1.95 (Deck: a quick kill in the mode is "really glitchy"): our arm / elbow / body / head steering kept running
// during the kill animation. ch+0x860 = Frank's current kill / action (-1 = none; the slaughter update 0x4BB3CF and
// the after-kill step 0x4E4F42 test it) - while it is set, all of it pauses (arms and head ease back).
static bool PsBusy(DWORD ch) { return g_psSusp || (ch && *(volatile int*)(ch + 0x860) != -1); }
static void PsArmPose(DWORD mesh, DWORD ch, DWORD ctl, float dt)
{
    DWORD skel = *(volatile DWORD*)(mesh + 0x474), mats = *(volatile DWORD*)(mesh + 8);
    if (!skel || !mats) return;
    if (skel != g_psArmSkel) { PsArmFind(skel); Log("pistol slaughter: cross aim - ch %08X mesh %08X", ch, mesh); }
    volatile float* R = (volatile float*)(ch + 0x28);
    static int nlog = 0;
    for (int side = 0; side < 2; ++side) {
        float* Q = g_psArmQ[side];
        if (g_psArmN[side] < 4) continue;
        volatile float* up = (volatile float*)(mats + 0x30 * g_psArmBones[side][0]);
        volatile float* hd = (volatile float*)(mats + 0x30 * g_psArmBones[side][3]);
        float J[3] = { up[9], up[10], up[11] };
        float want[4] = { 0, 0, 0, 1 };
        int hnd = *(volatile int*)(ctl + (side ? 0x548 : 0x558)), test = side ? g_psArmTestL : g_psArmTestR;
        float dir[3]; bool have = false;
        if (g_psOn && g_psCross && !PsBusy(ch)) {
            if (test != 999) {                                       // dev: fixed yaw in Frank's space
                float q = test * 0.0174533f;
                dir[0] = sinf(q); dir[1] = 0; dir[2] = cosf(q); have = true;
            } else if (hnd != -1 && PsTargetDir(ch, hnd, dir)) {
                DWORD o = ((DWORD (__cdecl*)(int))0x4A8D20)(hnd);
                if (o) {
                    float jw[3];
                    for (int k = 0; k < 3; ++k) jw[k] = J[0] * R[k] + J[1] * R[3 + k] + J[2] * R[6 + k] + *(volatile float*)(ch + 0x1C + 4 * k);
                    float w[3] = { *(volatile float*)(o + 0x1C) - jw[0], *(volatile float*)(o + 0x20) + 1.2f - jw[1], *(volatile float*)(o + 0x24) - jw[2] };
                    for (int r = 0; r < 3; ++r) dir[r] = w[0] * R[r * 3] + w[1] * R[r * 3 + 1] + w[2] * R[r * 3 + 2];
                    have = true;
                }
            }
        }
        // v1.100 (Deck 1.99 video: arms "a little out of control", both flew up over the head at 13.5 / 16 s when
        // a target dropped for a moment): with the mode on, a lost target keeps the last aim for 0.8 s
        static float lastDir[2][3]; static DWORD lastT[2] = { 0, 0 };
        if (have) { for (int k = 0; k < 3; ++k) lastDir[side][k] = dir[k]; lastT[side] = GetTickCount(); }
        else if (g_psOn && g_psCross && !PsBusy(ch) && lastT[side] && GetTickCount() - lastT[side] < 800) {
            for (int k = 0; k < 3; ++k) dir[k] = lastDir[side][k]; have = true;
        }
        if (have) {                                                  // v1.100: no more than 35 deg up / down
            float hl = sqrtf(dir[0] * dir[0] + dir[2] * dir[2]), lim = tanf(35.0f * 0.0174533f) * hl;
            if (hl > 0.01f) { if (dir[1] > lim) dir[1] = lim; if (dir[1] < -lim) dir[1] = -lim; }
        }
        DWORD skin = *(volatile DWORD*)(mesh + 4);
        if (have) {                                                  // v1.91: limit across-the-body / backwards
            float hl = sqrtf(dir[0] * dir[0] + dir[2] * dir[2]);
            if (hl > 0.01f) {
                float yaw = atan2f(dir[0], dir[2]) * 57.2958f, y0 = yaw;
                if (side == 0) { if (yaw < -g_psCrossLim) yaw = -g_psCrossLim; if (yaw > g_psSideLim) yaw = g_psSideLim; }
                else           { if (yaw > g_psCrossLim) yaw = g_psCrossLim; if (yaw < -g_psSideLim) yaw = -g_psSideLim; }
                if (yaw != y0) { dir[0] = sinf(yaw / 57.2958f) * hl; dir[2] = cosf(yaw / 57.2958f) * hl; }
            }
        }
        {                                                            // v1.91: straight elbow
            float target = 0.0f;
            if (have && g_psStraight) {
                float hl = sqrtf(dir[0] * dir[0] + dir[2] * dir[2]);
                float yaw = hl > 0.01f ? fabsf(atan2f(dir[0], dir[2])) * 57.2958f : 0.0f;
                target = yaw <= 30.0f ? 1.0f : yaw >= 90.0f ? 0.5f : 1.0f - 0.5f * (yaw - 30.0f) / 60.0f;
                // v1.97 (user: in the reel the elbow bends while he moves; "there wasn't much of an elbow bend when
                // moving"): walking / running keeps more of the walk anim's bend.
                float vx = *(volatile float*)(ch + 0x29C), vz = *(volatile float*)(ch + 0x2A4);
                // v1.100 (Deck 1.99: still "no elbow bend when moving and targeting"): moving = the walk / run anim's
                // own bend (no straightening at all); standing = straight as before
                if (vx * vx + vz * vz > 0.04f) target = 0.0f;
            }
            float& w = g_psElbowW[side]; float st = dt * 5.0f;
            w += (target - w) > st ? st : (target - w) < -st ? -st : (target - w);
            volatile float* el = (volatile float*)(mats + 0x30 * g_psArmBones[side][1]);
            if (w > 0.01f) {
                float E[3] = { el[9], el[10], el[11] };
                float a[3] = { hd[9] - E[0], hd[10] - E[1], hd[11] - E[2] }, b[3] = { E[0] - J[0], E[1] - J[1], E[2] - J[2] };
                float la = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]), lb = sqrtf(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]);
                float q[4];
                if (la > 0.01f && lb > 0.01f) {
                    for (int k = 0; k < 3; ++k) { a[k] /= la; b[k] /= lb; }
                    if (QFromTo(a, b, w * 0.97f, q)) PsTurnChain(mats, skin, side, 1, q, E);
                }
            }
        }
        if (have) {
            float u[3] = { hd[9] - J[0], hd[10] - J[1], hd[11] - J[2] };
            float lu = sqrtf(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]), lv = sqrtf(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
            if (lu > 0.01f && lv > 0.01f) {
                for (int k = 0; k < 3; ++k) { u[k] /= lu; dir[k] /= lv; }
                float ax[3] = { u[1] * dir[2] - u[2] * dir[1], u[2] * dir[0] - u[0] * dir[2], u[0] * dir[1] - u[1] * dir[0] };
                float sn = sqrtf(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]), cs = u[0] * dir[0] + u[1] * dir[1] + u[2] * dir[2];
                float ang = atan2f(sn, cs);
                if (sn > 1e-4f) {
                    if (ang > g_psCrossMax) ang = g_psCrossMax;
                    float h = ang * 0.5f, sh = sinf(h) / sn;
                    want[0] = ax[0] * sh; want[1] = ax[1] * sh; want[2] = ax[2] * sh; want[3] = cosf(h);
                }
                { static DWORD tl = 0; DWORD nw = GetTickCount(); if (test != 999 && nw - tl > 1500) { tl = nw;
                    Log("pistol slaughter: cross dbg %s test %d: arm (%.2f %.2f %.2f) want (%.2f %.2f %.2f) ang %.0f, Q (%.2f %.2f %.2f %.2f)",
                        side ? "L" : "R", test, u[0], u[1], u[2], dir[0], dir[1], dir[2], ang * 57.3f, Q[0], Q[1], Q[2], Q[3]); } }
                if (nlog < 10 && (nlog < 2 || ang > 0.5f)) { ++nlog; Log("pistol slaughter: cross aim %s arm %.0f deg off its target -> turned", side ? "left" : "right", ang * 57.3f); }
            }
        }
        // smooth: blend the applied rotation toward the wanted one (about 8 per second), then normalise
        float t = dt * 5.0f; if (t > 1.0f) t = 1.0f;                  // v1.97: 8 -> 5 per second (swings eased)
        float dot = Q[0] * want[0] + Q[1] * want[1] + Q[2] * want[2] + Q[3] * want[3]; float sg = dot < 0 ? -1.0f : 1.0f;
        {   // v1.100: at most 200 degrees per second (big target switches swung the arm too fast)
            float gap = 2.0f * acosf(fminf(1.0f, fabsf(dot)));              // angle between applied and wanted
            float maxStep = 200.0f * 0.0174533f * dt;
            if (gap > 1e-4f && gap * t > maxStep) t = maxStep / gap;
        }
        float len = 0; for (int k = 0; k < 4; ++k) { Q[k] += (want[k] * sg - Q[k]) * t; len += Q[k] * Q[k]; }
        len = sqrtf(len); if (len < 1e-6f) { Q[0] = Q[1] = Q[2] = 0; Q[3] = 1; continue; }
        for (int k = 0; k < 4; ++k) Q[k] /= len;
        if (Q[3] > 0.99999f || Q[3] < -0.99999f) continue;           // nothing to turn
        PsTurnChain(mats, skin, side, 0, Q, J);                      // whole arm about the shoulder (model + SKIN arrays)
    }
}
static void __cdecl PsPostPose(DWORD mesh)
{
    __try {
        DWORD ctl = *(volatile DWORD*)0x7CF804; if (!ctl) return;
        DWORD ch = ((DWORD (__cdecl*)(DWORD))0x4167C0)(*(volatile DWORD*)(ctl + 0x2C));
        if (!ch || *(volatile DWORD*)(ch + 0x94) != mesh) return;
        DWORD now = GetTickCount(); float dt = g_psHeadT ? (now - g_psHeadT) / 1000.0f : 0.0f; g_psHeadT = now;
        if (dt > 0.1f) dt = 0.1f;
        PsArmPose(mesh, ch, ctl, dt);                                // v1.90
        bool active = g_psOn && g_psLook != -1 && !PsBusy(ch);        // v1.95: not during a kill
        if (!active && fabsf(g_psHeadOff) < 0.001f) { g_psHeadOff = 0; return; }
        DWORD skel = *(volatile DWORD*)(mesh + 0x474), mats = *(volatile DWORD*)(mesh + 8);
        if (!skel || !mats) return;
        if (skel != g_psHeadSkel) {
            g_psHeadSkel = skel; g_psHeadBone = -1;
            int n = *(volatile int*)(skel + 0x48) + *(volatile int*)(skel + 0x4C); DWORD recs = *(volatile DWORD*)(skel + 0x50);
            char names[600] = ""; size_t nl = 0;
            for (int i = 0; i < n && i < 80 && recs; ++i) {
                const char* nm = (const char*)(recs + 0x88 * i + 0x6C);
                if (g_psHeadBone < 0) { const char* h = strstr(nm, "-head"); if (h && !h[5]) g_psHeadBone = i; }
                if (nl < sizeof(names) - 40) nl += snprintf(names + nl, sizeof(names) - nl, "%s ", nm);
            }
            Log("pistol slaughter: head bone %d (bones: %s)", g_psHeadBone, names);
        }
        if (g_psHeadBone < 0) return;
        volatile float* m = (volatile float*)(mats + 0x30 * g_psHeadBone);
        float want = 0;
        if (active) {
            DWORD o = ((DWORD (__cdecl*)(int))0x4A8D20)(g_psLook);
            if (o) {
                volatile float* R = (volatile float*)(ch + 0x28);
                float hp[3];                                         // head in world
                for (int k = 0; k < 3; ++k) hp[k] = m[9] * R[k] + m[10] * R[3 + k] + m[11] * R[6 + k] + *(volatile float*)(ch + 0x1C + 4 * k);
                float w[3] = { *(volatile float*)(o + 0x1C) - hp[0], *(volatile float*)(o + 0x20) + 1.6f - hp[1], *(volatile float*)(o + 0x24) - hp[2] };
                float d[3]; for (int r = 0; r < 3; ++r) d[r] = w[0] * R[r * 3] + w[1] * R[r * 3 + 1] + w[2] * R[r * 3 + 2];   // model space
                // v1.96 (Deck: "head turns to no one"): the face points along +row 2 (rig, standing: head row 2 =
                // 0.01 0.29 0.96, Frank's front = model +z). -row 2 was 180 off, so the turn always hit its limit.
                float fx = m[6], fz = m[8];                           // face direction now (model space)
                float a = atan2f(d[0], d[2]) - atan2f(fx, fz);
                while (a > 3.14159265f) a -= 6.2831853f; while (a < -3.14159265f) a += 6.2831853f;
                const float lim = 1.22f; want = a > lim ? lim : a < -lim ? -lim : a;
            }
        }
        float step = 5.0f * dt, diff = want - g_psHeadOff;
        g_psHeadOff += diff > step ? step : diff < -step ? -step : diff;
        float c = cosf(g_psHeadOff), s = sinf(g_psHeadOff);
        for (int r = 0; r < 3; ++r) {
            float x = m[r * 3], z = m[r * 3 + 2];
            m[r * 3] = x * c + z * s; m[r * 3 + 2] = -x * s + z * c;
        }
        // v1.95 (Deck: "franks head doesn't turn"): the face is drawn from the SKIN matrices (mesh+4, same rows,
        // position = bone minus bind offset - found with the v1.90 arms); only mesh+8 was turned, so nothing showed.
        // Same turn there, about the head bone's position.
        DWORD skin = *(volatile DWORD*)(mesh + 4);
        if (skin) {
            volatile float* k = (volatile float*)(skin + 0x30 * g_psHeadBone);
            for (int r = 0; r < 3; ++r) {
                float x = k[r * 3], z = k[r * 3 + 2];
                k[r * 3] = x * c + z * s; k[r * 3 + 2] = -x * s + z * c;
            }
            float px = k[9] - m[9], pz = k[11] - m[11];
            k[9] = m[9] + px * c + pz * s; k[11] = m[11] - px * s + pz * c;
        }
    } __except (1) {}
}
static __declspec(naked) void Stub_PoseTramp()
{
    __asm {
        push -1
        push 0x5EB2AE
        push 0x52CB27
        ret
    }
}
static __declspec(naked) void Stub_Pose()
{
    __asm {
        push ecx
        call Stub_PoseTramp                 // ECX still = mesh
        pop  ecx
        push eax
        push ecx
        call PsPostPose
        add  esp, 4
        pop  eax
        ret
    }
}
static void PsInstallHead()
{
    static const BYTE want[7] = { 0x6A, 0xFF, 0x68, 0xAE, 0xB2, 0x5E, 0x00 };
    if (memcmp((void*)0x52CB20, want, 7)) { Log("pistol slaughter: head look hook - code not as expected"); return; }
    BYTE b[7] = { 0xE9, 0, 0, 0, 0, 0x90, 0x90 }; *(DWORD*)(b + 1) = (DWORD)Stub_Pose - (0x52CB20 + 5);
    PsWrite(0x52CB20, b, 7);
    Log("pistol slaughter: head look installed (pose builder 0x52CB20)");
}
// v1.85 (user, Nov 25: the reel's target marks look like "4 red triangles"): the author's capture of the reel shows two
// diamonds of 4 red marks = the 4 solid ticks of slaughter_ret (alpha 255) WITHOUT its faint ring (alpha ~0.3-0.5).
// [Beta] PistolSlaughterReticle 0 = ticks only (reel look, default) / 1 = full ring. Done at draw time: the two
// slaughter reticle draws (0x4C6114 right, 0x4C66A6 left: call 0x510C20) go through Stub_RetDraw, which turns on the
// pieces below.
static void PsCall(DWORD at, void* fn);
static int g_psRetMode = 0; static DWORD g_psRetTarget = 0x510C20;   // target = what the call pointed at (the HUD-size hook)
// First try (alpha test at draw time) did nothing: the game queues its sprites and draws them later. So the stub
// draws the texture in PIECES instead: the 4 tick regions only (texels 13..19 across, 0..8 deep, of 32), and at
// the console size - the HUD code sizes the reticle in pixels of a 480-line screen (32 px x scale 1..2), so on
// 1440 lines it was 3x too small; k = screen height / 480 ([0x913254]). Args (cdecl): tex, x, y (top left), w, h,
// u0, v0, u1, v1 (texels), then 5 more passed through.
static int g_psRetPieces = 0;
// v1.89 (user, Nov 25: misc_arrow.tga "could be repurposed into the 4 ticks that target the enemies"): [Beta]
// PistolSlaughterArrows=1 - a LOCKED target gets 4 red TRIANGLES pointing in at him (the reel's marks) made from the
// menu arrow misc_arrow.tga (50x50 white triangle, black edge, points right; mini.vpp always_loaded, so it is in
// memory in every level; handle by name 0x50C750). The game's sprite calls can only flip, not turn, so the marks go
// through its free-quad call 0x510BE0(tex, float x[4], float y[4], float u[4], float v[4], blend a, blend b) ->
// 0x519F70 (4 corner points in screen pixels, u / v 0..[0x913B2C] / [0x913B3C]); colour = 0x510B60 as usual.
static int g_psArrows = 1, g_psArrowTex = -2, g_psArrowLog = 0;
static bool PsArrowMarks(float cx, float cy, float W, int blendA, int blendB)
{
    if (g_psArrowTex == -2) {
        g_psArrowTex = ((int (__cdecl*)(const char*, int))0x50C750)("misc_arrow.tga", -1);
        Log("pistol slaughter: arrow marks - misc_arrow.tga handle %d", g_psArrowTex);
    }
    if (g_psArrowTex < 0) return false;
    // u / v scale = the bound texture's (50 px picture in a 64 px texture = 0.78); the game sets [0x913B2C] /
    // [0x913B3C] when it binds a texture (0x5183B0), so it is read back after our own first draw and kept.
    static float sU = -1.0f, sV = -1.0f;
    float U = sU > 0 ? sU : 0.78125f, V = sV > 0 ? sV : 0.78125f;
    float S = W * 0.30f, R = W * 0.5f - S * 0.5f;
    float ox = (float)*(volatile int*)0x91325C - 0.5f, oy = (float)*(volatile int*)0x913260 - 0.5f;
    static const float dir[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };   // the way each mark points
    for (int i = 0; i < 4; ++i) {
        float dx = dir[i][0], dy = dir[i][1], px = -dy, py = dx;                    // texture u -> dir, v -> perp
        float mx = cx - dx * R + ox, my = cy - dy * R + oy;
        // v1.97 (user: "the inner points look chipped" - keep the black outline): misc_arrow's LOWER edge has a dark
        // nick by the tip (rows 26-27, x 32-35 of the 50 px picture). Each mark is now two half quads that both use
        // the clean UPPER half (v 0 .. 0.5), the second one mirrored - same outline and grain, no nick.
        for (int half = 0; half < 2; ++half) {
            float xs[4], ys[4], us[4], vs[4];
            static const float cu[4] = { 0, 1, 0, 1 }, cv[4] = { 0, 0, 1, 1 };     // strip order TL TR BL BR
            for (int k = 0; k < 4; ++k) {
                float qv = half ? 0.5f + cv[k] * 0.5f : cv[k] * 0.5f;            // quad position 0..1 across
                float tv = half ? (1.0f - cv[k]) * 0.5f : cv[k] * 0.5f;          // texture: upper half, mirrored
                xs[k] = mx + (cu[k] - 0.5f) * S * dx + (qv - 0.5f) * S * px;
                ys[k] = my + (cu[k] - 0.5f) * S * dy + (qv - 0.5f) * S * py;
                us[k] = cu[k] * U; vs[k] = tv * V;
            }
            ((void (__cdecl*)(int, float*, float*, float*, float*, int, int))0x510BE0)(g_psArrowTex, xs, ys, us, vs, blendA, blendB);
        }
    }
    if (sU < 0) { float u = *(volatile float*)0x913B2C, v = *(volatile float*)0x913B3C;
                  if (u > 0.0f && u <= 1.0f && v > 0.0f && v <= 1.0f) { sU = u; sV = v; Log("pistol slaughter: arrow texture uv scale %.4f %.4f", u, v); } }
    if (g_psArrowLog++ < 2) Log("pistol slaughter: arrow marks at %.0f,%.0f size %.0f (uv scale %.3f %.3f)", cx, cy, S, U, V);
    return true;
}
// v1.97 (1.96 video, 10-11 s: a locked man behind Frank in the camera line got his marks drawn on Frank's back and
// head): Frank's feet and head are projected (0x513F50, as PsValid) - a mark inside that box is not drawn.
static int g_psHideOnFrank = 1;
static bool PsMarkOnFrank(float cx, float cy)
{
    __try {
        DWORD ctl = *(volatile DWORD*)0x7CF804; if (!ctl) return false;
        DWORD ch = ((DWORD (__cdecl*)(DWORD))0x4167C0)(*(volatile DWORD*)(ctl + 0x2C)); if (!ch) return false;
        float f[3] = { *(volatile float*)(ch + 0x1C), *(volatile float*)(ch + 0x20), *(volatile float*)(ch + 0x24) };
        float hd[3] = { f[0], f[1] + 1.85f, f[2] };
        float fx, fy, fz, hx, hy, hz;
        typedef char (__cdecl* Proj_t)(float*, float*, float*, float*, int);
        if (!((Proj_t)0x513F50)(f, &fx, &fy, &fz, 0) || !((Proj_t)0x513F50)(hd, &hx, &hy, &hz, 0)) return false;
        float h = fy - hy; if (h < 20.0f) return false;
        float x = (fx + hx) * 0.5f, w = h * 0.2f;
        bool on = fabsf(cx - x) < w && cy > hy - h * 0.06f && cy < fy;
        static int nl = 0; if (on && nl++ < 3) Log("pistol slaughter: mark %.0f,%.0f is on Frank (head %.0f,%.0f feet %.0f,%.0f) - hidden", cx, cy, hx, hy, fx, fy);
        return on;
    } __except (1) { return false; }
}
static void __cdecl PsRetDraw(int* a)
{
    typedef void (__cdecl* Pic_t)(int, int, int, int, int, int, int, int, int, int, int, int, int, int);
    Pic_t pic = (Pic_t)g_psRetTarget;
    if (!g_psOn) { pic(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13]); return; }
    float k = *(volatile int*)0x913254 / 480.0f; if (k < 1.0f) k = 1.0f;
    float W = a[3] * k, H = a[4] * k, cx = a[1] + a[3] * 0.5f, cy = a[2] + a[4] * 0.5f;
    // v1.86 (user, Nov 25: "when no enemy is targeted I can see the reticle you are using now"): NO LOCK = the
    // game's own idle slaughter reticle (both hands centred, the full slaughter_ret ring) in neutral grey; a LOCK =
    // the 4 red marks. Hand from the return address (0x4C6119 right / 0x4C66AB left).
    int hand = a[-1] == 0x4C6119 ? 0 : 1;
    bool locked = false;
    __try { DWORD ctl = *(volatile DWORD*)0x7CF804; locked = ctl && *(volatile int*)(ctl + (hand ? 0x548 : 0x558)) != -1; } __except (1) {}
    if (!locked) ((void (__cdecl*)(int, int, int, int))0x510B60)(0x80, 0x80, 0x80, 0xFF);
    if (g_psRetMode || !locked) { pic(a[0], (int)(cx - W * 0.5f), (int)(cy - H * 0.5f), (int)W, (int)H, a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13]); return; }
    if (g_psHideOnFrank && PsMarkOnFrank(cx, cy)) return;              // v1.97
    if (g_psArrows && PsArrowMarks(cx, cy, W, a[11], a[12])) return;   // v1.89
    static const float box[4][4] = { { 13, 0, 19, 8 }, { 13, 24, 19, 32 }, { 0, 13, 8, 19 }, { 24, 13, 32, 19 } };   // x0 y0 x1 y1 of 32
    for (int i = 0; i < 4; ++i) {
        const float* b = box[i];
        int x0 = (int)(cx - W * 0.5f + W * b[0] / 32), y0 = (int)(cy - H * 0.5f + H * b[1] / 32);
        int x1 = (int)(cx - W * 0.5f + W * b[2] / 32), y1 = (int)(cy - H * 0.5f + H * b[3] / 32);
        // thicker marks (the reel's blobs): widen each tick 2.5x across its length, same texels (stretched)
        if (i < 2) { int c = (x0 + x1) / 2, hw = (int)((x1 - x0) * 1.25f); x0 = c - hw; x1 = c + hw; }
        else       { int c = (y0 + y1) / 2, hh = (int)((y1 - y0) * 1.25f); y0 = c - hh; y1 = c + hh; }
        int u0 = a[5] + (int)((a[7] - a[5]) * b[0] / 32), v0 = a[6] + (int)((a[8] - a[6]) * b[1] / 32);
        int u1 = a[5] + (int)((a[7] - a[5]) * b[2] / 32), v1 = a[6] + (int)((a[8] - a[6]) * b[3] / 32);
        pic(a[0], x0, y0, x1 - x0, y1 - y0, u0, v0, u1, v1, a[9], a[10], a[11], a[12], a[13]);
    }
    if (g_psRetPieces++ < 2) Log("pistol slaughter: reticle %dx%d -> 4 ticks at %.0fx%.0f (k %.2f, uv %d %d %d %d)", a[3], a[4], W, H, k, a[5], a[6], a[7], a[8]);
}
// v1.86: with NO lock on either hand the game draws nothing (its reticle block needs a slot target), but the reel
// shows the slaughter_ret ring when nothing is targeted (user, Nov 25) - and the game's own no-lock code centres both
// reticles at scale 2 (0x4C5600). So during the HUD pass (Hook_ScoreHud, every frame) we draw the full ring, neutral
// grey, at the screen centre, 32 x 2 x (screen height / 480).
static int g_psIdleRing = 0;                                       // v1.87: [Beta] PistolSlaughterIdleRing (Deck: not liked)
static void PsIdleReticle()
{
    if (!g_psOn || !g_psIdleRing) return;
    __try {
        DWORD ctl = *(volatile DWORD*)0x7CF804; if (!ctl) return;
        if (*(volatile int*)(ctl + 0x558) != -1 || *(volatile int*)(ctl + 0x548) != -1) return;
        int tex = *(volatile int*)0x66738C; if (tex == -1 || !tex) return;
        int SW = *(volatile int*)0x913250, SH = *(volatile int*)0x913254; if (SW <= 0 || SH <= 0) return;
        float k = SH / 480.0f; if (k < 1.0f) k = 1.0f;
        int sz = (int)(64 * k);
        ((void (__cdecl*)(int, int, int, int))0x510B60)(0x80, 0x80, 0x80, 0xFF);
        typedef void (__cdecl* Pic_t)(int, int, int, int, int, int, int, int, int, int, int, int, int, int);
        ((Pic_t)0x510C20)(tex, SW / 2 - sz / 2, SH / 2 - sz / 2, sz, sz, 0, 0, 32, 32, 0, 0,
                          *(volatile int*)0x6766D4, *(volatile int*)0x6766D8, 0);
    } __except (1) {}
}
static __declspec(naked) void Stub_RetDraw()
{
    __asm {
        lea  eax, [esp + 4]
        push eax
        call PsRetDraw
        add  esp, 4
        ret
    }
}
// v1.87 dev check: which gun fires (0x434D50(ch, weapon index) at 0x4C2CA0) - logs the first 12 shots in the mode.
static int g_psFireGap = 450;                                     // v1.89: [Beta] PistolSlaughterFireGap (ms between shots)
static int g_psFlinchOn = 1, g_psFlinchH = -1; static DWORD g_psFlinchT = 0;   // v1.98
static int __cdecl Hook_PsFire(DWORD ch, int idx)
{
    static int n = 0; if (g_psOn && n < 12) { ++n; Log("pistol slaughter: fire weapon index %d (%s gun)", idx, idx ? "left" : "right"); }
    // v1.88 (Deck: back to the enemies, camera facing them - "when I shot they were still getting killed without
    // looking at them, punisher was shooting upwards"): in slaughter the bullet flies straight to the hand's slot
    // target (0x501E50) wherever the gun points. A target behind Frank (the arm can't aim at him, PsTargetDir) is
    // taken out of the slot for this one shot, so the bullet goes where the gun really points.
    // v1.91 (Deck again: "frank having his back to the enemies and the camera facing towards the enemies and
    // targeting them"): un-aimed shots still flew along the CAMERA ray and killed them. Now a gun does NOT FIRE when
    // its man is behind Frank, nor (no man) when the camera looks more than 100 degrees away from Frank's front
    // (camera rows [0x67AB78], forward = row 2; Frank's forward = row 2 of ch+0x28). Returning 0 = "no weapon this
    // frame" (0x4C2CAE je 0x4C2F00) - the trigger just does nothing for that gun.
    DWORD ctl = *(volatile DWORD*)0x7CF804; int slot = idx ? 0x548 : 0x558, held = -1;
    if (g_psOn && ctl && (idx == 0 || idx == 1)) {
        int hnd = *(volatile int*)(ctl + slot); float dir[3];
        bool behind = false;
        if (hnd != -1 && ((DWORD (__cdecl*)(int))0x4A8D20)(hnd)) behind = !PsTargetDir(ch, hnd, dir);
        else {
            volatile float* cr = (volatile float*)0x67AB78; volatile float* m = (volatile float*)(ch + 0x28);
            float cx = cr[6], cz = cr[8], fx = m[6], fz = m[8];
            float lc = sqrtf(cx * cx + cz * cz), lf = sqrtf(fx * fx + fz * fz);
            if (lc > 0.1f && lf > 0.1f && (cx * fx + cz * fz) / (lc * lf) < -0.17f) behind = true;
        }
        if (behind) {
            static int nb = 0; if (nb++ < 6) Log("pistol slaughter: %s gun - %s behind Frank, no shot", idx ? "left" : "right", hnd != -1 ? "target" : "camera aim");
            return 0;
        }
    }
    int res = ((int (__cdecl*)(DWORD, int))0x434D50)(ch, idx);
    if (held != -1 && *(volatile int*)(ctl + slot) == -1) *(volatile int*)(ctl + slot) = held;
    // v1.89 (user, Nov 25: "the firing happens a lot faster than what's in the beta footage"; reel = one gun about
    // every 0.45 s, the two guns taking turns): weapon +0x84 = its REFIRE timer (end time in game ms [0x676BCC], -1 =
    // none; 0x4C2CB8 waits for it). A fresh shot (new end time) is stretched to [Beta] PistolSlaughterFireGap ms for
    // that gun. PC rig: every shot of BOTH guns runs through the left weapon's timer (+0x84 of 0x434D50(ch, 1); the
// right one's never moves, game refire 140 ms) and the game takes turns between the guns itself - so the gap is
// the time between ANY two shots: 450 ms = the reel. 0 = the game's own speed.
    if (g_psOn && res && (idx == 0 || idx == 1)) __try {
        static int seen[2] = { -1, -1 }; static int nlog = 0;
        int now = *(volatile int*)0x676BCC; volatile int* t = (volatile int*)(res + 0x84); int v = *t;
        if (g_psFireGap > 0 && v >= 0 && v != seen[idx] && v - now > 0 && v - now < 5000) {
            if (g_psFlinchOn && ctl) { g_psFlinchH = *(volatile int*)(ctl + slot); g_psFlinchT = GetTickCount() + 70; }   // v1.98
            if (v - now < g_psFireGap) *t = now + g_psFireGap;
            seen[idx] = *t;
            if (nlog++ < 6) Log("pistol slaughter: %s gun shot - refire was %d ms, now %d", idx ? "left" : "right", v - now, *t - now);
        }
    } __except (1) {}
    return res;
}
static void PsInstallRetDraw()
{
    { BYTE* f = (BYTE*)0x4C2CA0; if (f[0] == 0xE8 && (DWORD)(0x4C2CA5 + *(int*)(f + 1)) == 0x434D50) PsCall(0x4C2CA0, (void*)Hook_PsFire); }
    const DWORD at[2] = { 0x4C6114, 0x4C66A6 };
    for (int i = 0; i < 2; ++i) {
        BYTE* p = (BYTE*)at[i];
        DWORD tgt = p[0] == 0xE8 ? at[i] + 5 + *(int*)(p + 1) : 0;
        if (!tgt || tgt == (DWORD)Stub_RetDraw || (i == 1 && tgt != g_psRetTarget)) { Log("pistol slaughter: reticle draw %08X not as expected", at[i]); continue; }
        g_psRetTarget = tgt;                                      // 0x510C20 or the HUD-size wrapper - chained
        PsCall(at[i], (void*)Stub_RetDraw);
    }
}
// v1.82: OWN TARGET PICKER. The game's 0x4C6BB0 only fills an EMPTY slot, scores by distance from the screen centre
// and tests sight from ch+0x350 (high) - so both hands stayed on far enemies behind booths (their bullets hit the
// booth) while a gunman 3 m away was never picked (PC Lucky's Bar). Every 300 ms: candidates = the game's own
// slaughter filter 0x4BC8C0(ctl, ch, obj) + on screen (0x513F50(&pos, &x, &y, &z, 0), pos = 0x416D60(obj, &pos))
// + clear line from GUN height (0x544240(from, to, hit, 5), true = blocked). Nearest two win; a held target stays
// until it is no longer valid or someone at least 40 % closer shows up. Lock = write the slot + 0x4B6F50(ctl, hand)
// (the game's lock sound / track object, as 0x4C71C0 does).
struct PsCand { DWORD obj; int h; float d; };
static bool PsValid(DWORD ctl, DWORD ch, DWORD o, float* dist)
{
    if (!o || o == ch || *(volatile int*)(o + 0x10) != 0) return false;
    if (!((char (__cdecl*)(DWORD, DWORD, DWORD))0x4BC8C0)(ctl, ch, o)) return false;
    float pos[3]; ((void (__cdecl*)(DWORD, float*))0x416D60)(o, pos);
    float sx = 0, sy = 0, sz = 0;
    if (!((char (__cdecl*)(float*, float*, float*, float*, int))0x513F50)(pos, &sx, &sy, &sz, 0)) return false;
    float from[3] = { *(volatile float*)(ch + 0x1C), *(volatile float*)(ch + 0x20) + 1.3f, *(volatile float*)(ch + 0x24) };
    float dx = pos[0] - from[0], dy = pos[1] - from[1], dz = pos[2] - from[2];
    *dist = sqrtf(dx * dx + dy * dy + dz * dz);
    if (*dist > 40.0f) return false;
    {   // v1.88: while Frank runs (the game turns him to the run direction, PsBody can't) a man behind him is no
        // target - the camera may still see him (Deck test). Standing, the body turns to him, so he stays valid.
        float vx = *(volatile float*)(ch + 0x29C), vy = *(volatile float*)(ch + 0x2A0), vz = *(volatile float*)(ch + 0x2A4);
        const volatile float* m = (const volatile float*)(ch + 0x28);
        float hl = sqrtf(dx * dx + dz * dz);
        if (vx * vx + vy * vy + vz * vz > 0.04f && hl > 0.01f && (dx * m[6] + dz * m[8]) / hl < -0.1f) return false;
        // v1.96 (Deck: "when I enter slaughter mode punisher completely turns around in a 180 if I'm standing still"):
        // standing, a man more than ~100 degrees off Frank's front is no target either, so the body never spins round.
        if (hl > 0.01f && (dx * m[6] + dz * m[8]) / hl < -0.17f) return false;
    }
    static BYTE hit[512]; memset(hit, 0, sizeof(hit));
    if (((char (__cdecl*)(float*, float*, void*, int))0x544240)(from, pos, hit, 5)) return false;
    return true;
}
// v1.97 (Deck 1.96: targets "jump around rather than stay on one target until they are dead"; "if I turn the camera
// or frank too much I lose the target"): the log showed the hands swapping targets every pick, held men dropped
// 1 s after leaving the screen, and a 40 % closer man stealing a lock. Now a HELD target is kept while he is alive
// and valid for slaughter (0x4BC8C0), within 45 m and no more than 150 degrees off Frank's front - on screen or
// not; a wall between him and the gun drops him only after 1.5 s. Nobody steals a lock. A free hand takes the
// nearest NEW man on its own side (the other side if there is none); with only one man both guns take him, and
// when a second man shows up the hand on the far side moves over. Sides are sorted only when both hands are new.
static DWORD g_psBlockT[2] = { 0, 0 };
static int g_psMine[2] = { -1, -1 };     // v1.98: our own last lock per hand (the game clears a slot now and then)
static int g_psKeepLog = 0;
#define PS_DROP(why) { if (g_psKeepLog++ < 30) Log("pistol slaughter: %s hand drops %08X - %s", hnd ? "left" : "right", h, why); return false; }
static bool PsKeep(DWORD ctl, DWORD ch, int h, int hnd, DWORD now)
{
    if (h == -1) return false;
    DWORD o = ((DWORD (__cdecl*)(int))0x4A8D20)(h);
    if (!o || o == ch || *(volatile int*)(o + 0x10) != 0) PS_DROP("gone");
    // the slaughter filter refuses a man for a moment while he ducks / dives (rig: a held man dropped and taken back
    // 300 ms later). Dead (state +0xDC 4 or the corpse flag B08 & 0x100000) = drop now; other refusals: 1 s grace.
    static DWORD refT[2] = { 0, 0 };
    if (!((char (__cdecl*)(DWORD, DWORD, DWORD))0x4BC8C0)(ctl, ch, o)) {
        if (*(volatile int*)(o + 0xDC) == 4 || (*(volatile DWORD*)(o + 0xB08) & 0x100000)) { refT[hnd] = 0; PS_DROP("dead"); }
        if (!refT[hnd]) refT[hnd] = now;
        if (now - refT[hnd] > 1000) { refT[hnd] = 0; PS_DROP("refused by the slaughter filter 1 s"); }
    } else refT[hnd] = 0;
    float pos[3]; ((void (__cdecl*)(DWORD, float*))0x416D60)(o, pos);
    float from[3] = { *(volatile float*)(ch + 0x1C), *(volatile float*)(ch + 0x20) + 1.3f, *(volatile float*)(ch + 0x24) };
    float dx = pos[0] - from[0], dy = pos[1] - from[1], dz = pos[2] - from[2];
    if (dx * dx + dy * dy + dz * dz > 45.0f * 45.0f) PS_DROP("over 45 m");
    const volatile float* m = (const volatile float*)(ch + 0x28);
    float hl = sqrtf(dx * dx + dz * dz);
    if (hl > 0.01f && (dx * m[6] + dz * m[8]) / hl < -0.87f) PS_DROP("over 150 deg off Frank's front");
    static BYTE hit[512]; memset(hit, 0, sizeof(hit));
    if (!((char (__cdecl*)(float*, float*, void*, int))0x544240)(from, pos, hit, 5)) { g_psBlockT[hnd] = 0; return true; }
    if (!g_psBlockT[hnd]) g_psBlockT[hnd] = now;
    if (now - g_psBlockT[hnd] < 1500) return true;                     // behind a wall: 1.5 s grace
    PS_DROP("behind a wall 1.5 s");
}
static float PsYawDeg(DWORD ch, int h)                                  // + = Frank's right
{
    float d[3]; if (h == -1 || !PsTargetDir(ch, h, d)) return 0.0f;
    return atan2f(d[0], d[2]) * 57.2958f;
}
static int g_psPickLogs = 0;
static void PsPick(DWORD ctl)
{
    DWORD ch = ((DWORD (__cdecl*)(DWORD))0x4167C0)(*(volatile DWORD*)(ctl + 0x2C)); if (!ch) return;
    PsCand c[48]; int n = 0, guard = 0;
    for (DWORD o = *(volatile DWORD*)0x6CD870; o && o != 0x6CD638 && guard < 200; o = *(volatile DWORD*)(o + 0x238), ++guard) {
        float d; if (n < 48 && PsValid(ctl, ch, o, &d)) { c[n].obj = o; c[n].h = *(volatile int*)(o + 0x14); c[n].d = d; ++n; }
    }
    for (int i = 1; i < n; ++i) for (int j = i; j > 0 && c[j].d < c[j - 1].d; --j) { PsCand t = c[j]; c[j] = c[j - 1]; c[j - 1] = t; }
    const int offs[2] = { 0x558, 0x548 };
    int cur[2] = { *(volatile int*)(ctl + 0x558), *(volatile int*)(ctl + 0x548) };
    DWORD now = GetTickCount();
    // v1.98 (rig: the left hand flipped between two men with no drop): the game empties a slot by itself at times;
    // our last lock for that hand is taken back if it is still good.
    for (int hnd = 0; hnd < 2; ++hnd)
        if (cur[hnd] == -1 && g_psMine[hnd] != -1) {
            static int nl = 0; if (nl++ < 6) Log("pistol slaughter: %s slot emptied by the game - %08X taken back if still good", hnd ? "left" : "right", g_psMine[hnd]);
            cur[hnd] = g_psMine[hnd];
        }
    int want[2];
    for (int hnd = 0; hnd < 2; ++hnd) {
        want[hnd] = PsKeep(ctl, ch, cur[hnd], hnd, now) ? cur[hnd] : -1;
        if (want[hnd] == -1) g_psBlockT[hnd] = 0;
    }
    if (want[0] != -1 && want[0] == want[1]) {                          // both on one man - another one there?
        bool other = false; for (int i = 0; i < n; ++i) if (c[i].h != want[0]) other = true;
        if (other) { if (PsYawDeg(ch, want[0]) >= 0.0f) want[1] = -1; else want[0] = -1; }
    }
    bool fresh[2] = { false, false };
    for (int hnd = 0; hnd < 2; ++hnd) {
        if (want[hnd] != -1) continue;
        int own = -1, any = -1;
        for (int i = 0; i < n; ++i) {
            if (c[i].h == want[hnd ^ 1]) continue;
            if (any < 0) any = i;
            float y = PsYawDeg(ch, c[i].h);
            if (own < 0 && (hnd == 0 ? y > -g_psCrossLim : y < g_psCrossLim)) own = i;
        }
        int b = own >= 0 ? own : any;
        if (b >= 0) { want[hnd] = c[b].h; fresh[hnd] = true; }
    }
    for (int hnd = 0; hnd < 2; ++hnd) if (want[hnd] == -1 && want[hnd ^ 1] != -1) want[hnd] = want[hnd ^ 1];   // one man: both guns
    if (fresh[0] && fresh[1] && want[0] != want[1] && PsYawDeg(ch, want[0]) < PsYawDeg(ch, want[1]) - 3.0f) {
        int t = want[0]; want[0] = want[1]; want[1] = t;
        static int ns = 0; if (ns++ < 6) Log("pistol slaughter: hands swap targets (each takes the man on its side)");
    }
    // v1.84 (user, Nov 25: "it's like a chain"): CHAIN (default) - the head stays on the man it looks at until he is
    // gone, then turns to the OTHER hand's target (the one already locked) while the freed hand locks someone new.
    // First look = the nearer target. [Beta] PistolSlaughterLook=1: v1.83 rule, always the FARTHER of the two.
    if (g_psLookMode == 0) {
        if (g_psLook == -1 || (g_psLook != want[0] && g_psLook != want[1])) {
            int keep = -1;                                            // the target that was already locked before
            for (int hnd = 0; hnd < 2; ++hnd) if (want[hnd] != -1 && want[hnd] == cur[hnd]) keep = want[hnd];
            if (keep == -1) {                                         // both new: the nearer one
                float bd = 1e9f;
                for (int hnd = 0; hnd < 2; ++hnd) for (int i = 0; i < n; ++i) if (c[i].h == want[hnd] && c[i].d < bd) { bd = c[i].d; keep = want[hnd]; }
                if (keep == -1) keep = want[0] != -1 ? want[0] : want[1];
            }
            g_psLook = keep;
        }
    } else {
        float dl[2] = { -1, -1 };
        for (int hnd = 0; hnd < 2; ++hnd) {
            if (want[hnd] == -1) continue;
            DWORD o = ((DWORD (__cdecl*)(int))0x4A8D20)(want[hnd]); if (!o) continue;
            float dx = *(volatile float*)(o + 0x1C) - *(volatile float*)(ch + 0x1C), dz = *(volatile float*)(o + 0x24) - *(volatile float*)(ch + 0x24);
            dl[hnd] = dx * dx + dz * dz;
        }
        g_psLook = dl[0] < 0 && dl[1] < 0 ? -1 : (dl[1] > dl[0] ? want[1] : want[0]);
    }
    { static int lastLook = -2; if (g_psLook != lastLook && g_psPickLogs < 40) Log("pistol slaughter: head looks at %08X", g_psLook); lastLook = g_psLook; }
    for (int hnd = 0; hnd < 2; ++hnd) {
        g_psMine[hnd] = want[hnd];
        if (want[hnd] == *(volatile int*)(ctl + offs[hnd])) continue;
        if (want[hnd] == cur[hnd]) { *(volatile int*)(ctl + offs[hnd]) = want[hnd]; continue; }   // taken back, quietly
        *(volatile int*)(ctl + offs[hnd]) = want[hnd];
        if (want[hnd] != -1) {
            ((void (__cdecl*)(DWORD, int))0x4B6F50)(ctl, hnd);
            *(volatile float*)(ctl + (hnd ? 0x554 : 0x564)) = 2.0f;   // v1.83: new lock = reticle starts big, the HUD tightens it
        }
        if (g_psPickLogs++ < 40) Log("pistol slaughter: %s hand -> %08X (%d in sight)", hnd ? "left" : "right", want[hnd], n);
    }
}
// v1.82 dev: why an enemy is not picked - every 2 s logs each living character near Frank with the slaughter
// filter result 0x4BC8C0(ctl, ch, obj) and the fields it tests (+0xDC state 1/2/4 refused in slaughter, +0xB08 &
// 0x100000, +0x84 & 4). Character list 0x6CD870, next +0x238, end 0x6CD638.
static int g_psDiagN = 0; static DWORD g_psDiagT = 0;
static void PsDiag(DWORD ctl)
{
    DWORD now = GetTickCount(); if (g_psDiagN >= 2 || (int)(now - g_psDiagT) < 2000) return;
    g_psDiagT = now; ++g_psDiagN;
    DWORD ch = ((DWORD (__cdecl*)(DWORD))0x4167C0)(*(volatile DWORD*)(ctl + 0x2C)); if (!ch) return;
    int n = 0;
    for (DWORD o = *(volatile DWORD*)0x6CD870; o && o != 0x6CD638 && n < 40; o = *(volatile DWORD*)(o + 0x238), ++n) {
        if (o == ch) continue;
        float dx = *(volatile float*)(o + 0x1C) - *(volatile float*)(ch + 0x1C), dz = *(volatile float*)(o + 0x24) - *(volatile float*)(ch + 0x24);
        float dist = sqrtf(dx * dx + dz * dz); if (dist > 30.0f) continue;
        char ok = ((char (__cdecl*)(DWORD, DWORD, DWORD))0x4BC8C0)(ctl, ch, o);
        Log("pistol slaughter diag: %08X h %08X %.1f m type %d state(+DC) %d B08 %08X 84 %08X health %.0f -> %s%s%s",
            o, *(volatile DWORD*)(o + 0x14), dist, *(volatile int*)(o + 0x10), *(volatile int*)(o + 0xDC),
            *(volatile DWORD*)(o + 0xB08), *(volatile DWORD*)(o + 0x84), *(volatile float*)(o + 0x288), ok ? "OK" : "refused",
            *(volatile int*)(ctl + 0x558) == (int)*(volatile DWORD*)(o + 0x14) ? " [right]" : "",
            *(volatile int*)(ctl + 0x548) == (int)*(volatile DWORD*)(o + 0x14) ? " [left]" : "");
    }
}
// v1.79: both per-hand reticles RED like the reel (right tint 0x80,0x80,0x80 pushes at 0x4C607B / 0x4C6080 / 0x4C6085).
static void PsTint(bool red)
{
    static const BYTE grey = 0x80, zero = 0, redv = 0xBE;
    if (*(BYTE*)0x4C607A != 0x68 || *(BYTE*)0x4C607F != 0x68 || *(BYTE*)0x4C6084 != 0x68) return;
    PsWrite(0x4C607B, red ? &zero : &grey, 1); PsWrite(0x4C6080, red ? &zero : &grey, 1); PsWrite(0x4C6085, red ? &redv : &grey, 1);
}
// v1.81 TEST (user, Nov 25: "more like late game - subtle black and white with Punisher and enemies still in colour").
// FOUND: retail already does that. In slaughter (+0x1F3) the character draw turns alpha writes on (0x430E7D / 0x43102C,
// flagged corpses 0x41551E / 0x415D7D) and the B&W shader keeps colour where the frame alpha > 0.3 - but only with a
// 32-bit back buffer WITH alpha. "Resolution Bit Depth" 16 (registry; the launcher's default) gives R5G6B5 + the
// 16-bit shader slaughter_mode_16 (no colour kept, not even blood). Fix = [Display] AlphaBackBuffer (below).
// Our part for the pistol mode: the B&W strength (pushed into 0x514BC0 at 0x45D795, 1.0) scaled by
// [Developer] PistolSlaughterGrey while the pistol mode is on.
static void PsCall(DWORD at, void* fn)
{
    BYTE b[5] = { 0xE8 }; *(DWORD*)(b + 1) = (DWORD)fn - (at + 5); PsWrite(at, b, 5);
}
static float g_psStrength = 1.0f;
// v1.97 (user: "when it starts and ends it's very abrupt. Maybe we can work the retail start and stop into this"):
// our start / end were an instant switch (the reel cuts both with title cards). Retail pieces used now, [Beta]
// PistolSlaughterTransitions=1: the retail screen pulse 0x512780(0.55, 0, 7) (start 0x4C1662 and end 0x4B8545), the
// retail start effect 0x40E5C0([0x61FB88], room ch+0x98, pos ch+0x1C, frame ch+0x28, 0, -1, -1, -1) (0x4C1A88), the
// black-and-white strength fading in over 0.5 s and out over 0.7 s, slow motion ramping the same way and the level
// music coming back over the fade-out. (The retail start / end ANIMS put the guns away for knives - not usable.)
static int g_psTrans = 1, g_psFadeDir = 0; static float g_psFade = 1.0f; static DWORD g_psFadeT0 = 0; static float g_psMusBack = -1.0f;
// v1.81 TEST: the "keep colour" test of the B&W shader reads the frame's ALPHA. The game asks for an A8R8G8B8 back
// buffer only in true full screen (0x511E2C); windowed / borderless (how the Widescreen Fix and the Deck run it) takes
// the desktop format (0x511DCC, X8R8G8B8 = no alpha) -> blood and characters can never keep their colour in B&W.
// [Display] AlphaBackBuffer=1: X8R8G8B8 (22) -> A8R8G8B8 (21) there. EAX (the original format) stays for the checks.
static __declspec(naked) void Stub_BackBufferFormat()
{
    __asm {
        push eax
        cmp  eax, 22
        jne  store
        mov  eax, 21
    store:
        mov  dword ptr ds:[0x913C58], eax
        pop  eax
        ret
    }
}
static void __cdecl Stub_BwStrength(float s)         // replaces call 0x514BC0(strength) at 0x45D79A
{
    if (g_psOn || g_psFadeDir < 0) s *= g_psStrength * g_psFade;     // v1.97: fades
    ((void (__cdecl*)(float))0x514BC0)(s);
}
static bool g_psHooks = false;
static void PsInstallHooks()
{
    if (g_psHooks) return;
    g_psHooks = true;
    static const BYTE want[6] = { 0x8B, 0x44, 0x24, 0x10, 0x50, 0xE8 };
    if (memcmp((void*)0x45D795, want, 6)) { Log("pistol slaughter: B&W strength hook - code not as expected"); return; }
    PsCall(0x45D79A, (void*)Stub_BwStrength);    // 0x45D795: mov eax,[esp+0x10]; push eax; call 0x514BC0
    Log("pistol slaughter: black-and-white strength %.2f", g_psStrength);
}
// v1.88 (user, Nov 25: "in the beta footage when he is targeting straight on his arms are fully extended, kinda like
// when he fine aims"): STRAIGHT ARMS. Animation records = static array 0xC9C988..0xCB8B88, 0x24 each (name 0x18,
// +0x1C = animation data). While the mode is on, Frank's dual-pistol STAND record (pnsh_dpst_stand.rfa) plays the
// dual-pistol FINE AIM data (pnsh_dpst_aim.rfa, arms out straight); walking / running keep their own (slight elbow
// bend, as in the reel). Tested live on PC: the switch shows at once. [Beta] PistolSlaughterStraightArms (default 1).
static DWORD g_psStandRec = 0, g_psAimRec = 0, g_psStandOrig = 0;
static void PsStraightArms(bool on)
{
    __try {
        if (!g_psStandRec) {
            for (DWORD r = 0xC9C988; r < 0xCB8B88 && *(const char*)r; r += 0x24) {
                if (!strcmp((const char*)r, "pnsh_dpst_stand.rfa")) g_psStandRec = r;
                else if (!strcmp((const char*)r, "pnsh_dpst_aim.rfa")) g_psAimRec = r;
            }
            if (!g_psStandRec || !g_psAimRec) { g_psStandRec = 1; Log("pistol slaughter: straight arms - animations not found"); return; }
            Log("pistol slaughter: straight arms - stand %08X, fine aim %08X", g_psStandRec, g_psAimRec);
        }
        if (g_psStandRec == 1) return;
        volatile DWORD* s = (volatile DWORD*)(g_psStandRec + 0x1C); DWORD aim = *(volatile DWORD*)(g_psAimRec + 0x1C);
        if (on && g_psStraight && aim) { if (*s != aim) { g_psStandOrig = *s; *s = aim; } }
        else if (g_psStandOrig) { if (*s == aim) *s = g_psStandOrig; g_psStandOrig = 0; }
    } __except (1) {}
}
// v1.89 (user, Nov 25: "currently the normal level music plays"): SLAUGHTER MUSIC. skeleton.tbl's slaughter_start /
// slaughter_end still call the sounds "SL Mode" / "SL Mode End", which only the 2004 PS2 demo's music.tbl defined
// (SFX_SL_MODE_1 = 24 s track, end = SFX_SL_MODE_2 = 7.8 s sting); both wav files are still in the PC audio.vpp.
// Played by file name the way the game plays its briefing voices: id = 0x53A4F0(name, 5.0, 10.0, 1.0, 1, 0), play
// handle = 0x53BC70(id, 0, 0, 1.0, 3, 1), stop = 0x53A900(handle). Level music is turned down meanwhile with the
// game's own slaughter music volume 0x53A6E0 (value [0x6775E4]; retail slaughter uses 0.5), restored after.
// v1.91 (Deck: "hard to hear as the normal stage music plays on top of it"): [0x6775E4] is not the music. The level
// music is a STREAM (0x53BFF0 plays it, music manager 0x535B30 / 0x535BB0; retail knife slaughter swaps it for
// SL_BG_<lvl>_<n> at 0x4C16F5); its volume = 0x53C330(v), value [0xE6173C] (the manager's fades set it). Now set to
// 0 while the mode runs (again each tick, in case a fade raised it) and put back at the end.
// [Beta] PistolSlaughterMusic=1. RECOIL: the fire anim chooser 0x41AA10 plays no fire anim in slaughter (0x41AC8D
// jne 0x41ACA9 = 75 1A); NOPed while the mode is on, so Frank's dual-pistol fire / alt-fire anims play.
// [Beta] PistolSlaughterRecoil=1.
static int g_psMusic = 1, g_psRecoil = 1, g_psMusH = -1; static DWORD g_psMusT = 0; static float g_psMusVol = -1.0f;
static int PsPlayWav(const char* f)
{
    int id = ((int (__cdecl*)(const char*, float, float, float, int, int))0x53A4F0)(f, 5.0f, 10.0f, 1.0f, 1, 0);
    if (id == -1) return -1;
    return ((int (__cdecl*)(int, int, int, float, int, int))0x53BC70)(id, 0, 0, 1.0f, 3, 1);
}
static void PsMusic(int mode)                                      // 1 = start, 2 = keep going (tick), 0 = end
{
    if (!g_psMusic) return;
    __try {
        if (mode == 1) {
            if (g_psMusVol < 0) { g_psMusVol = *(volatile float*)0xE6173C; if (!(g_psMusVol > 0.05f && g_psMusVol <= 1.0f)) g_psMusVol = 1.0f; }
            ((void (__cdecl*)(float))0x53C330)(0.0f);
            g_psMusH = PsPlayWav("SFX_SL_MODE_1.wav"); g_psMusT = GetTickCount();
            Log("pistol slaughter: music SFX_SL_MODE_1 (handle %d), level music %.2f -> 0", g_psMusH, g_psMusVol);
        } else if (mode == 2) {
            if (*(volatile float*)0xE6173C != 0.0f) ((void (__cdecl*)(float))0x53C330)(0.0f);   // a game fade may raise it again
            if (GetTickCount() - g_psMusT >= 24000) {                // the track is 24.0 s - start it again
                if (g_psMusH != -1) ((void (__cdecl*)(int))0x53A900)(g_psMusH);
                g_psMusH = PsPlayWav("SFX_SL_MODE_1.wav"); g_psMusT = GetTickCount();
            }
        } else {
            if (g_psMusH != -1) ((void (__cdecl*)(int))0x53A900)(g_psMusH);
            g_psMusH = -1;
            int h = PsPlayWav("SFX_SL_MODE_2.wav");
            if (g_psTrans && g_psMusVol >= 0) g_psMusBack = g_psMusVol;     // v1.97: PsFadeTick brings it back
            else if (g_psMusVol >= 0) ((void (__cdecl*)(float))0x53C330)(g_psMusVol);
            Log("pistol slaughter: music end sting SFX_SL_MODE_2 (handle %d), level music back to %.2f", h, g_psMusVol);
            g_psMusVol = -1.0f;
        }
    } __except (1) { Log("pistol slaughter: music - exception"); }
}
// v1.91: QUICK KILLS. In slaughter the QK picker 0x4C83F0 keeps only Slaughter (knife) kills: 0x4C8955 / 0x4C89EC
// read +0x1F3 (8A 81 F3 01 00 00 / 8A 90 F3 01 00 00). While the pistol mode is on both reads give 0
// (xor al,al / xor dl,dl + NOPs), so Frank gets his NORMAL quick kills (the 2004 pistol mode's own 4 kills -
// pnsh_sm_gut / kickrip / groinkick / cutlegs - are missing in every build). [Beta] PistolSlaughterNormalQK=1.
static int g_psNormalQK = 1;
static void PsQkPatch(bool on)
{
    static const BYTE oA[6] = { 0x8A, 0x81, 0xF3, 0x01, 0x00, 0x00 }, oD[6] = { 0x8A, 0x90, 0xF3, 0x01, 0x00, 0x00 };
    static const BYTE nA[6] = { 0x32, 0xC0, 0x90, 0x90, 0x90, 0x90 }, nD[6] = { 0x32, 0xD2, 0x90, 0x90, 0x90, 0x90 };
    // v1.95 (Deck: a quick kill "kicks me out of the mode"): after a kill (ch+0x860 back to -1) the step at
    // 0x4E4F4F ends slaughter (0x4B6FA0 at 0x4E4FF4) unless the knife mode's timers ctl+0x1690 / +0x1694 run -
    // the pistol mode never sets them. That call (E8 -> 0x4B6FA0; args pushed / popped around it) is NOPed while on.
    {
        static BYTE orig[5]; static bool have = false; static const BYTE nop5[5] = { 0x90, 0x90, 0x90, 0x90, 0x90 };
        BYTE* q = (BYTE*)0x4E4FF4;
        if (!have && q[0] == 0xE8 && (DWORD)(0x4E4FF9 + *(int*)(q + 1)) == 0x4B6FA0) { memcpy(orig, q, 5); have = true; }
        if (have) {
            if (on && q[0] == 0xE8) PsWrite(0x4E4FF4, nop5, 5);
            else if (!on && q[0] == 0x90) PsWrite(0x4E4FF4, orig, 5);
        }
    }
    if (on && g_psNormalQK) {
        if (!memcmp((void*)0x4C8955, oA, 6)) PsWrite(0x4C8955, nA, 6);
        if (!memcmp((void*)0x4C89EC, oD, 6)) PsWrite(0x4C89EC, nD, 6);
    } else {
        if (!memcmp((void*)0x4C8955, nA, 6)) PsWrite(0x4C8955, oA, 6);
        if (!memcmp((void*)0x4C89EC, nD, 6)) PsWrite(0x4C89EC, oD, 6);
    }
}
static void PsRecoil(bool on)
{
    PsQkPatch(on);                                                   // v1.91 (same on / off points)
    static const BYTE orig[2] = { 0x75, 0x1A }, nop2[2] = { 0x90, 0x90 };
    if (on && g_psRecoil) { if (!memcmp((void*)0x41AC8D, orig, 2)) PsWrite(0x41AC8D, nop2, 2); }
    else if (!memcmp((void*)0x41AC8D, nop2, 2)) PsWrite(0x41AC8D, orig, 2);
}
static void PsCamera(bool on);                                   // v1.98 (below)
static int g_psFlash = 0;   // v1.100: [Beta] PistolSlaughterStartFlash (Deck 1.99: "not a fan of the pulsing screen" - the reel has none)
static void PsPulse(bool start)
{
    if (!g_psFlash) return;
    __try {
        ((void (__cdecl*)(float, int, int))0x512780)(0.55f, 0, 7);
        if (!start) return;
        DWORD ctl = *(volatile DWORD*)0x7CF804; if (!ctl) return;
        DWORD ch = ((DWORD (__cdecl*)(DWORD))0x4167C0)(*(volatile DWORD*)(ctl + 0x2C)); if (!ch) return;
        int id = *(volatile int*)0x61FB88;
        if (id > 0) ((int (__cdecl*)(int, DWORD, DWORD, DWORD, int, int, int, int))0x40E5C0)(id, *(volatile DWORD*)(ch + 0x98), ch + 0x1C, ch + 0x28, 0, -1, -1, -1);
        static int nl = 0; if (nl++ < 2) Log("pistol slaughter: start pulse + retail start effect (id %d)", id);
    } __except (1) { Log("pistol slaughter: start / end pulse - exception"); }
}
static void PsFadeTick()
{
    if (!g_psFadeDir) return;
    __try {
        DWORD ctl = *(volatile DWORD*)0x7CF804;
        float k = (GetTickCount() - g_psFadeT0) / (g_psFadeDir > 0 ? 500.0f : 700.0f); if (k > 1.0f) k = 1.0f;
        if (g_psFadeDir > 0) {
            if (!g_psOn) { g_psFadeDir = 0; g_psFade = 1.0f; return; }
            g_psFade = k; *(volatile float*)0x6769FC = 1.0f + (g_psSlow - 1.0f) * k;
            if (k >= 1.0f) g_psFadeDir = 0;
            return;
        }
        if (g_psOn || !ctl || *(volatile BYTE*)(ctl + 0x1F3)) {          // started again / retail knives / level gone
            g_psFadeDir = 0; g_psFade = 1.0f;
            if (!ctl && g_psMusBack >= 0) { ((void (__cdecl*)(float))0x53C330)(g_psMusBack); g_psMusBack = -1.0f; }
            return;
        }
        g_psFade = 1.0f - k;
        *(volatile BYTE*)0x70E231 = k < 1.0f ? 1 : 0;
        *(volatile float*)0x6769FC = g_psSlow + (1.0f - g_psSlow) * k;
        if (g_psMusBack >= 0) ((void (__cdecl*)(float))0x53C330)(g_psMusBack * k);
        if (k >= 1.0f) { g_psFadeDir = 0; g_psFade = 1.0f; g_psMusBack = -1.0f; Log("pistol slaughter: fade-out done"); }
    } __except (1) { g_psFadeDir = 0; g_psFade = 1.0f; }
}
static void PsSet(bool on)
{
    DWORD ctl = *(volatile DWORD*)0x7CF804; if (!ctl) return;
    static const BYTE jmpB = 0xEB, jeB = 0x74, nops[6] = { 0x90, 0x90, 0x90, 0x90, 0x90, 0x90 };
    if (on) {
        if (*(BYTE*)0x4C2C81 != 0x74 || *(BYTE*)0x4C5C71 != 0x0F) { Log("pistol slaughter: code not as expected - not started"); return; }
        memcpy(g_psHudOrig, (void*)0x4C5C71, 6);
        PsWrite(0x4C2C81, &jmpB, 1); PsWrite(0x4C5C71, nops, 6);
        // v1.87 (Deck: "I can only shoot from the right hand gun"): fire 0x4C2A30 picks the LEFT gun for hand 1 only
        // when not in slaughter (0x4C2AF5 test +0x1F3; jne 0x4C2B19 at 0x4C2AFD = 75 1A) -> NOPs while on.
        if (*(BYTE*)0x4C2AFD == 0x75 && *(BYTE*)0x4C2AFE == 0x1A) PsWrite(0x4C2AFD, nops, 2);
        *(volatile BYTE*)(ctl + 0x1F3) = 1;
        *(volatile BYTE*)0x70E231 = 1;
        *(volatile float*)0x6769FC = g_psTrans ? 1.0f : g_psSlow;       // v1.97: ramps in PsFadeTick
        if (g_psTrans) { g_psFadeDir = 1; g_psFadeT0 = GetTickCount(); g_psFade = 0.0f; PsPulse(true); } else g_psFade = 1.0f;
        if (!g_psFromButton && *(volatile float*)(ctl + 0x168C) < 10.0f) *(volatile float*)(ctl + 0x168C) = 10.0f;
        PsTint(true);                                                // v1.79
        PsInstallHooks();                                            // v1.81
        { static bool head = false; if (!head) { head = true; PsInstallHead(); PsInstallRetDraw(); } }   // v1.83 / v1.85
        g_psOn = 1; g_psNextPick = 0; g_psBodyT = 0; g_psDiagN = 0; g_psMine[0] = g_psMine[1] = -1;
        PsRecoil(true); PsMusic(1);                                  // v1.89
        PsCamera(true);                                              // v1.98
        Log("pistol slaughter: ON (slow-mo %.2f, %s)", g_psSlow, g_psFromButton ? "Slaughter button, the meter runs down" : "dev key");
    } else {
        ((void (__cdecl*)(DWORD, int))0x4C5690)(ctl, 2);
        *(volatile BYTE*)(ctl + 0x1F3) = 0;
        if (g_psTrans && g_psOn) { g_psFadeDir = -1; g_psFadeT0 = GetTickCount(); g_psFade = 1.0f; PsPulse(false); }   // v1.97
        else { *(volatile BYTE*)0x70E231 = 0; *(volatile float*)0x6769FC = 1.0f; }
        if (*(BYTE*)0x4C2C81 == 0xEB) PsWrite(0x4C2C81, &jeB, 1);
        if (*(BYTE*)0x4C2AFD == 0x90) { static const BYTE j[2] = { 0x75, 0x1A }; PsWrite(0x4C2AFD, j, 2); }   // v1.87
        if (*(BYTE*)0x4C5C71 == 0x90) PsWrite(0x4C5C71, g_psHudOrig, 6);
        PsTint(false);
        PsStraightArms(false);                                       // v1.88
        PsRecoil(false); if (g_psOn) PsMusic(0);                     // v1.89
        PsCamera(false);                                             // v1.98
        g_psOn = 0; g_psLook = -1; g_psOffT = GetTickCount(); g_psSusp = 0;   // v1.95 / v1.96
        Log("pistol slaughter: OFF");
    }
}
// v1.82: THE SLAUGHTER BUTTON. [Beta] PistolSlaughter2004=1: pressing Slaughter (player action 31, dispatcher
// 0x4C0480(ctl, action, ...)) with DUAL PISTOLS out (anim set 15) and the game's own start conditions met (not in
// slaughter, no start lock ctl+0x28 & 0x10000, meter ctl+0x168C >= 2.0 [0x5F7EC8]) starts the pistol mode instead
// of the knives. The meter runs down as usual (the slaughter player update drains it and ends the mode below 0.4;
// PistolSlaughterTick sees +0x1F3 go and restores everything). Pressing Slaughter again while on does nothing.
// Other weapons: the retail knife mode, untouched. Hook = jmp at the dispatcher start (8 bytes: sub esp,0x44 /
// mov eax,[0x6798E8]).
static bool __cdecl PsButton(DWORD ctl)
{
    __try {
        if (!g_psBeta || !ctl || ctl != *(volatile DWORD*)0x7CF804) return false;
        if (g_psOn) {                                                  // v1.87: Slaughter again = end the mode (an
            DWORD now = GetTickCount();                                 // unlimited meter never ends it - Deck)
            static DWORD last = 0; if (now - last > 400) { last = now; Log("pistol slaughter: Slaughter pressed again - mode ended"); PsSet(false); }
            return true;
        }
        // v1.95 (Deck: "if I try and go back in right away I go into normal slaughter mode"): within 3 s of the
        // pistol mode ending, a kill / end anim may still hold another anim set - still the pistol mode then.
        if (PlayerAnimSet() != 15) return false;                       // not dual pistols -> the knives (v1.96: the
                                                                       // v1.95 3 s rule gave knife kills - removed)
        if (*(volatile BYTE*)(ctl + 0x1F3) || (*(volatile DWORD*)(ctl + 0x28) & 0x10000)) return false;
        if (*(volatile float*)(ctl + 0x168C) < *(volatile float*)0x5F7EC8) return false;   // the game says "not enough"
        g_psFromButton = 1; PsSet(true);
        return g_psOn != 0;
    } __except (1) { return false; }
}
// v1.96 (Deck 1.95: still kicked out after a quick kill, then knife Slaughter kills): the QUICK KILL button (player
// action 22) in the pistol mode PAUSES the mode - +0x1F3 off, so the game picks and plays a NORMAL kill in normal
// state (no slaughter end after it, the weapon can be re-drawn - weapon switch is refused in slaughter, 0x4DCFA0,
// which kept Frank on one pistol and ended the mode). Music, slow motion, filter stay. PistolSlaughterTick turns
// +0x1F3 back on once the kill is over (ch+0x860 = -1) and the anim set is dual pistols again (15); after 10 s
// without that the mode ends. A press with no kill in reach resumes on the next tick.
static void __cdecl PsQkPress(DWORD ctl)
{
    __try {
        if (!g_psOn || g_psSusp || !ctl || ctl != *(volatile DWORD*)0x7CF804) return;
        g_psSusp = 1; g_psSuspT = GetTickCount();
        *(volatile BYTE*)(ctl + 0x1F3) = 0;
        static int n = 0; if (n++ < 8) Log("pistol slaughter: quick kill button - mode paused for the kill");
    } __except (1) {}
}
static __declspec(naked) void Stub_Action()
{
    __asm {
        cmp  dword ptr [esp + 8], 22
        jne  chk31
        pushad
        push dword ptr [esp + 0x24]
        call PsQkPress
        add  esp, 4
        popad
        jmp  orig
    chk31:
        cmp  dword ptr [esp + 8], 31
        jne  orig
        pushad
        push dword ptr [esp + 0x24]
        call PsButton
        add  esp, 4
        test al, al
        popad
        jz   orig
        xor  eax, eax
        ret
    orig:
        sub  esp, 0x44
        mov  eax, dword ptr ds:[0x6798E8]
        push 0x4C0488
        ret
    }
}
static void PsInstallButton()
{
    static const BYTE want[8] = { 0x83, 0xEC, 0x44, 0xA1, 0xE8, 0x98, 0x67, 0x00 };
    if (memcmp((void*)0x4C0480, want, 8)) { Log("pistol slaughter: Slaughter button hook - code not as expected"); return; }
    BYTE b[8] = { 0xE9, 0, 0, 0, 0, 0x90, 0x90, 0x90 }; *(DWORD*)(b + 1) = (DWORD)Stub_Action - (0x4C0480 + 5);
    PsWrite(0x4C0480, b, 8);
    Log("pistol slaughter: 2004 pistol Slaughter Mode on the Slaughter button (dual pistols)");
}
// v1.98 (overnight, "surprise me"): ENEMY FLINCH. Retail still has the slaughter hit reactions for men -
// skeleton.tbl "Slaughter Mode" group: actions slaughter_flinch_front / back (305 / 306 = male_sm_flinch_fr / bk.rfa)
// - and the code that played them (0x50A03C front / 0x50A0E7 back) is orphaned (Ghidra: in no function). Its two
// calls are replayed on a pistol hit: anim = 0x418CC0(*(man+0x260)+0xCC, 10, 0x131 / 0x132) (-> 0x418AA0(table,
// action + 0x66)), then 0x529640(man mesh +0x94, anim, 1.0, 0, 0). 70 ms after a fresh shot, if the man is still
// alive and valid; front / back from his facing; at most every 0.5 s per man. [Beta] PistolSlaughterFlinch=1.
static void PsFlinchTick(DWORD ctl, DWORD ch)
{
    if (g_psFlinchH == -1 || (int)(GetTickCount() - g_psFlinchT) < 0) return;
    int h = g_psFlinchH; g_psFlinchH = -1;
    __try {
        DWORD o = ((DWORD (__cdecl*)(int))0x4A8D20)(h);
        if (!o || o == ch || *(volatile int*)(o + 0x10) != 0 || *(volatile int*)(o + 0xDC) == 4) return;
        if (!((char (__cdecl*)(DWORD, DWORD, DWORD))0x4BC8C0)(ctl, ch, o)) return;
        static int lastH[8]; static DWORD lastT[8]; static int rr = 0; DWORD now = GetTickCount();
        for (int i = 0; i < 8; ++i) if (lastH[i] == h && now - lastT[i] < 500) return;
        lastH[rr] = h; lastT[rr] = now; rr = (rr + 1) & 7;
        DWORD tset = *(volatile DWORD*)(o + 0x260); if (!tset) return;
        DWORD tbl = *(volatile DWORD*)(tset + 0xCC), mesh = *(volatile DWORD*)(o + 0x94); if (!tbl || !mesh) return;
        const volatile float* m = (const volatile float*)(o + 0x28);
        float dx = *(volatile float*)(ch + 0x1C) - *(volatile float*)(o + 0x1C), dz = *(volatile float*)(ch + 0x24) - *(volatile float*)(o + 0x24);
        bool front = dx * m[6] + dz * m[8] >= 0.0f;
        DWORD anim = ((DWORD (__cdecl*)(DWORD, int, int))0x418CC0)(tbl, 10, front ? 0x131 : 0x132);
        static int nl = 0;
        if (!anim) { if (nl++ < 4) Log("pistol slaughter: flinch - no %s anim for %08X", front ? "front" : "back", h); return; }
        ((void (__cdecl*)(DWORD, DWORD, float, int, int))0x529640)(mesh, anim, 1.0f, 0, 0);
        if (nl++ < 6) Log("pistol slaughter: %08X flinches (%s, anim %08X)", h, front ? "front" : "back", anim);
    } __except (1) { static int ne = 0; if (ne++ < 3) Log("pistol slaughter: flinch - exception"); }
}
// v1.98: PER-HAND TARGET BUTTONS (the PS2 demo's cut "Slaughter Target Left / Right" controls). In the pistol mode
// D-pad LEFT moves the LEFT gun to the next man to the left, D-pad RIGHT moves the RIGHT gun to the next man to
// the right (wraps round; keyboard [ and ]). The D-pad switches weapons otherwise, which slaughter refuses anyway.
// The new lock is held like any other (PsKeep). [Beta] PistolSlaughterTargetButtons=1.
static int g_psTgtBtn = 1;
static void PsCycle(DWORD ctl, int hnd)
{
    DWORD ch = ((DWORD (__cdecl*)(DWORD))0x4167C0)(*(volatile DWORD*)(ctl + 0x2C)); if (!ch) return;
    const int offs[2] = { 0x558, 0x548 };
    int cur = *(volatile int*)(ctl + offs[hnd]), other = *(volatile int*)(ctl + offs[hnd ^ 1]);
    float y0 = cur != -1 ? PsYawDeg(ch, cur) : (hnd == 0 ? -999.0f : 999.0f);
    int best = -1, wrap = -1; float bestY = 0, wrapY = 0, guard = 0;
    for (DWORD o = *(volatile DWORD*)0x6CD870; o && o != 0x6CD638 && guard < 200; o = *(volatile DWORD*)(o + 0x238), ++guard) {
        float d; if (!PsValid(ctl, ch, o, &d)) continue;
        int h = *(volatile int*)(o + 0x14); if (h == cur || h == other) continue;
        float y = PsYawDeg(ch, h);
        if (hnd == 0) {                                               // right gun: next man to the right
            if (y > y0 + 1.0f && (best < 0 || y < bestY)) { best = h; bestY = y; }
            if (wrap < 0 || y < wrapY) { wrap = h; wrapY = y; }
        } else {                                                      // left gun: next man to the left
            if (y < y0 - 1.0f && (best < 0 || y > bestY)) { best = h; bestY = y; }
            if (wrap < 0 || y > wrapY) { wrap = h; wrapY = y; }
        }
    }
    int pick = best != -1 ? best : wrap;
    if (pick == -1) { Log("pistol slaughter: %s target button - nobody else in sight", hnd ? "left" : "right"); return; }
    *(volatile int*)(ctl + offs[hnd]) = pick; g_psMine[hnd] = pick;
    ((void (__cdecl*)(DWORD, int))0x4B6F50)(ctl, hnd);
    *(volatile float*)(ctl + (hnd ? 0x554 : 0x564)) = 2.0f;
    g_psBlockT[hnd] = 0;
    static int nl = 0; if (nl++ < 12) Log("pistol slaughter: %s target button -> %08X (%.0f deg)", hnd ? "left" : "right", pick, PsYawDeg(ch, pick));
}
static void PsButtonsTick(DWORD ctl)
{
    if (!g_psTgtBtn) return;
    static bool was[2] = { false, false };
    bool fg = false; { DWORD pid = 0; GetWindowThreadProcessId(GetForegroundWindow(), &pid); fg = pid == GetCurrentProcessId(); }
    bool k[2] = { g_raw[P_DRIGHT] || (fg && (GetAsyncKeyState(VK_OEM_6) & 0x8000)),
                  g_raw[P_DLEFT]  || (fg && (GetAsyncKeyState(VK_OEM_4) & 0x8000)) };
    for (int hnd = 0; hnd < 2; ++hnd) { if (k[hnd] && !was[hnd]) PsCycle(ctl, hnd); was[hnd] = k[hnd]; }
}
// v1.98: [Beta] PistolSlaughterCamera=1 - the retail Slaughter camera (start 0x4C1A69: 0x403D90(cam, 0) then
// 0x4C1AB3: 0x403F90(cam, 0) = camera mode +0x23C 10; end 0x4B7069: 0x404280(cam); cam = ctl+0x200).
// Rig: during the mode = the close, wide retail slaughter view. v1.99b: the "view stays wider afterwards" issue is FIXED (PsCamTick waits for the angle blend). Was: after the end the view stayed wider /
// farther than before (cam+0x3AC / +0x3B0 FOV blend is not it) - so OFF by default until found.
static int g_psCam = 0, g_psCamOn = 0; static DWORD g_psCamEndT = 0;
// v1.99b diag: the camera object's first 0x800 bytes before the mode, compared 3 s after the way back (PsCamTick)
static float g_psFovBefore = 0;   // v1.99b: Frank's view angle (ch+0x264 -> +0x214) before the mode
static DWORD g_psCamSnap[0x200]; static DWORD g_psCamSnapCam = 0, g_psCamCmpT = 0;
static void PsCamCompare(DWORD cam)
{
    int n = 0; char b[200];
    for (int i = 0; i < 0x200 && n < 60; ++i) {
        DWORD o = g_psCamSnap[i], v = *(volatile DWORD*)(cam + i * 4);
        if (o == v) continue;
        float fo = *(float*)&o, fv = *(float*)&v;
        bool fl = (fabsf(fo) > 1e-4f && fabsf(fo) < 1e5f) || (fabsf(fv) > 1e-4f && fabsf(fv) < 1e5f);
        snprintf(b, sizeof(b), "camera diff +%03X: %08X -> %08X%s", i * 4, o, v, fl ? "" : "");
        if (fl) snprintf(b + strlen(b), sizeof(b) - strlen(b), "  (%.4f -> %.4f)", fo, fv);
        Log("%s", b); ++n;
    }
    Log("camera diff: %d dword(s) differ from before the mode", n);
}
static void PsCamera(bool on)
{
    __try {
        DWORD ctl = *(volatile DWORD*)0x7CF804; if (!ctl) { g_psCamOn = 0; return; }
        DWORD cam = *(volatile DWORD*)(ctl + 0x200); if (!cam) return;
        if (on && g_psCam && !g_psCamOn) {
            memcpy(g_psCamSnap, (void*)cam, sizeof(g_psCamSnap)); g_psCamSnapCam = cam;
            {   DWORD chf = ((DWORD (__cdecl*)(DWORD))0x4167C0)(*(volatile DWORD*)(ctl + 0x2C));
                DWORD vw = chf ? *(volatile DWORD*)(chf + 0x264) : 0;
                g_psFovBefore = vw ? *(volatile float*)(vw + 0x214) : 0; }
            ((char (__cdecl*)(DWORD, int))0x403D90)(cam, 0);
            ((void (__cdecl*)(DWORD, int))0x403F90)(cam, 0);
            g_psCamOn = 1; Log("pistol slaughter: retail slaughter camera on (mode %d)", *(volatile int*)(cam + 0x23C));
        } else if (!on && g_psCamOn) {
            ((void (__cdecl*)(DWORD))0x404280)(cam);
            g_psCamEndT = GetTickCount();                            // PsCamTick finishes it (0x406370)
            g_psCamOn = 0; Log("pistol slaughter: retail slaughter camera off (mode %d)", *(volatile int*)(cam + 0x23C));
        }
    } __except (1) { g_psCamOn = 0; Log("pistol slaughter: camera - exception"); }
}
// The retail end camera 0x404280 only starts the way back and keeps mode 10; the knife mode's timers finish it.
// Ours: 0.8 s later, still mode 10 and no slaughter -> 0x406370(cam, 0) = normal camera (mode 1), as the game does.
static void PsCamTick()
{
    if (g_psCamCmpT && GetTickCount() - g_psCamCmpT > 3000) {
        g_psCamCmpT = 0;
        __try { DWORD ctl = *(volatile DWORD*)0x7CF804; DWORD cam = ctl ? *(volatile DWORD*)(ctl + 0x200) : 0;
                static int nc = 0; if (cam && cam == g_psCamSnapCam && nc++ < 2) PsCamCompare(cam); } __except (1) {}
    }
    if (!g_psCamEndT || GetTickCount() - g_psCamEndT < 300) return;
    __try {
        DWORD ctl = *(volatile DWORD*)0x7CF804; if (!ctl || *(volatile BYTE*)(ctl + 0x1F3) || g_psOn) { g_psCamEndT = 0; return; }
        DWORD cam = *(volatile DWORD*)(ctl + 0x200); if (!cam || *(volatile int*)(cam + 0x23C) != 10) { g_psCamEndT = 0; return; }
        // v1.99b (the "view stays wider" issue - camera diff on the rig): 0x404280 starts a view-angle blend 90 -> 60
        // (cam +0x3AC / +0x3B0, progress +0x3A0). Mode 1 (0x406370) stops updating it, so switching at 0.8 s froze it
        // at ~0.66 = ~70 degrees = wider than before. Wait until the blend is done (max 3 s), then end it at 1.0.
        float prog = *(volatile float*)(cam + 0x3A0);
        if (prog < 0.999f && GetTickCount() - g_psCamEndT < 3000) return;
        g_psCamEndT = 0;
        if (prog < 0.999f) *(volatile float*)(cam + 0x3A0) = 1.0f;
        Log("pistol slaughter: camera blend %.2f at the switch back", prog);
        ((char (__cdecl*)(DWORD, int))0x406370)(cam, 0);
        // v1.99b (the "view stays wider" issue): with +0x1F3 on, the camera code (0x406370's slaughter branch, reached
        // from the start call 0x403D90) sets Frank's view angle ch+0x264 -> +0x214 to the slaughter 90 (0x61E7F8).
        // The knife mode's exit puts it back with 0x403D90(cam, 1) (60 = 0x42700000, zoom state reset) - ours did
        // not. Same call now (mode is 1 again, which it needs), then the angle from before the mode if still off.
        ((char (__cdecl*)(DWORD, int))0x403D90)(cam, 1);
        DWORD chf = ((DWORD (__cdecl*)(DWORD))0x4167C0)(*(volatile DWORD*)(ctl + 0x2C));
        DWORD vw = chf ? *(volatile DWORD*)(chf + 0x264) : 0;
        float now = vw ? *(volatile float*)(vw + 0x214) : 0;
        if (vw && g_psFovBefore > 10.0f && g_psFovBefore < 120.0f && fabsf(now - g_psFovBefore) > 0.01f) *(volatile float*)(vw + 0x214) = g_psFovBefore;
        Log("pistol slaughter: camera back to normal (mode %d), view angle %.1f (before the mode %.1f, after the reset %.1f)",
            *(volatile int*)(cam + 0x23C), vw ? *(volatile float*)(vw + 0x214) : 0.0f, g_psFovBefore, now);
        g_psCamCmpT = GetTickCount();
    } __except (1) {}
}
static void PistolSlaughterTick()
{
    PsFadeTick();
    PsCamTick();                                                      // v1.98                                                     // v1.97
    if (!g_psVk && !g_psOn) return;
    static bool was = false;
    bool k = g_psVk && (GetAsyncKeyState(g_psVk) & 0x8000) != 0;
    __try {
        if (k && !was) { if (!g_psOn) g_psFromButton = 0; PsSet(!g_psOn); }
        was = k;
        if (!g_psOn) return;
        DWORD ctl = *(volatile DWORD*)0x7CF804;
        if (!ctl) {                                                   // level gone: put music volume / recoil back
            g_psOn = 0; PsRecoil(false); g_psMusH = -1;
            if (g_psMusVol >= 0) { ((void (__cdecl*)(float))0x53C330)(g_psMusVol); g_psMusVol = -1.0f; }
            return;
        }
        if (g_psSusp) {                                               // v1.96: paused for a quick kill
            DWORD chs = ((DWORD (__cdecl*)(DWORD))0x4167C0)(*(volatile DWORD*)(ctl + 0x2C));
            DWORD nw = GetTickCount();
            if (nw - g_psSuspT > 300 && chs && *(volatile int*)(chs + 0x860) == -1 && PlayerAnimSet() == 15) {   // the kill itself, not PsBusy (which counts the pause)
                g_psSusp = 0; *(volatile BYTE*)(ctl + 0x1F3) = 1;
                static int n = 0; if (n++ < 8) Log("pistol slaughter: kill over - mode back on (%u ms)", nw - g_psSuspT);
            } else if (nw - g_psSuspT > 10000) {
                g_psSusp = 0; *(volatile BYTE*)(ctl + 0x1F3) = 1;     // so PsSet(false) cleans up as usual
                Log("pistol slaughter: no dual pistols 10 s after the kill - mode ended"); PsSet(false); return;
            } else { *(volatile BYTE*)0x70E231 = 1; PsMusic(2); return; }
        }
        if (!*(volatile BYTE*)(ctl + 0x1F3)) { Log("pistol slaughter: the game ended the mode"); PsSet(false); return; }
        if (!g_psFromButton && *(volatile float*)(ctl + 0x168C) < 5.0f) *(volatile float*)(ctl + 0x168C) = 10.0f;
        // v1.91 (Deck: a quick kill in the mode = a knife Slaughter kill, then "reverts to his double knife pose with no
        // knifes"): the kill's anims change the anim set for a moment and this check ended the mode half-way. Now the
        // set must be off dual pistols for 4 s in a row (a real weapon change) before the mode ends.
        { static DWORD off = 0; DWORD nw = GetTickCount();
          if (!g_psFromButton || PlayerAnimSet() == 15) off = 0;
          else if (!off) off = nw;
          else if (nw - off > 4000) { off = 0; Log("pistol slaughter: weapon changed - mode ended"); PsSet(false); return; } }
        *(volatile BYTE*)0x70E231 = 1;
        PsStraightArms(true);                                         // v1.88 (re-applied if a level load reset it)
        PsMusic(2);                                                   // v1.89
        { DWORD chb = ((DWORD (__cdecl*)(DWORD))0x4167C0)(*(volatile DWORD*)(ctl + 0x2C));
          if (!PsBusy(chb)) {                                         // v1.95: not during a kill
            PsArms(ctl);                                              // v1.79
            PsBody(ctl);                                              // v1.82
            PsButtonsTick(ctl);                                       // v1.98
          }
          if (g_psFlinchOn && chb) PsFlinchTick(ctl, chb); }          // v1.98
        PsDiag(ctl);                                                  // v1.82 dev
        DWORD now = GetTickCount();
        if ((int)(now - g_psNextPick) >= 0) {
            g_psNextPick = now + 300;
            if (!g_psNoPick) PsPick(ctl);                             // v1.82: own picker (was 0x4C6BB0 on empty slots)
        }
    } __except (1) { Log("pistol slaughter: exception - switched off"); g_psOn = 0; PsStraightArms(false); PsRecoil(false); }
}
static void PieceAgeTick(DWORD now);
static void GibBloodTick()
{
    PieceAgeTick(GetTickCount());                                  // v1.74 / v1.113: every frame (stats + pool room)
    PistolSlaughterTick();                                         // v1.78 test
    Reticle2004Tick();                                             // v1.77
    DeathVarietyTick();                                            // v1.76
    RagdollRetryTick();                                            // v1.76
    KillTestTick();                                                // v1.76 dev
    ChipperTick();                                                 // v1.101
    if (!g_splatN && !g_bleedN && !g_stumpN) return;
    DWORD now = GetTickCount();
    bool paused = false;
    __try { paused = *(volatile BYTE*)0x736109 != 0; } __except (1) {}
    if (paused || g_photo) {                                       // nothing moves: wait, do not call it a landing
        for (int i = 0; i < g_bleedN; ++i) { g_bleed[i].lastMove = now; g_bleed[i].start += 20; }
        for (int i = 0; i < g_stumpN; ++i) { g_stumpList[i].start += 20; g_stumpList[i].still = now; if (g_stumpList[i].rest) g_stumpList[i].next = now + 300; }
        for (int i = 0; i < g_splatN; ++i) if ((int)(g_splat[i].due - now) < 0) g_splat[i].due = now + 15;
        return;
    }
    StumpBleedTick(now);                                           // v1.70
    for (int i = 0; i < g_splatN; ) {                              // head pop splatter: a spot as soon as a maker is free
        if ((int)(now - g_splat[i].due) >= 0 && DropMakersFree() > 3) {
            FreeDrops(g_splat[i].p, 3, 12);
            g_splat[i] = g_splat[--g_splatN]; continue;
        }
        if ((int)(now - g_splat[i].due) > 3000) { g_splat[i] = g_splat[--g_splatN]; continue; }   // never got a maker
        ++i;
    }
    for (int i = 0; i < g_bleedN; ) {
        BleedPiece& b = g_bleed[i];
        bool drop = now - b.start > 9000;
        __try {
            if (((DWORD (__cdecl*)(DWORD))0x4A8D20)(b.handle) != b.obj) drop = true;     // the piece is gone
            if (!drop) {
                float p[3]; for (int k = 0; k < 3; ++k) p[k] = *(volatile float*)(b.obj + 0x1C + 4 * k);
                float dx = p[0] - b.last[0], dy = p[1] - b.last[1], dz = p[2] - b.last[2];
                if (dx * dx + dy * dy + dz * dz > 0.0004f) {              // moved more than 2 cm since the last check
                    b.moved = true; b.lastMove = now; for (int k = 0; k < 3; ++k) b.last[k] = p[k];
                    if ((int)(now - b.nextDrip) >= 0 && b.drips < 8 && DropMakersFree() > 3) { FreeDrops(p, 1, 10); b.nextDrip = now + 150; ++b.drips; }   // v1.73: 150 ms, max 8
                } else if (b.moved && !b.landed && now - b.lastMove > 300) {   // at rest: the landing splat
                    if (DropMakersFree() > 3) {
                        FreeDrops(p, 4, 12); b.landed = true;
                        if (g_landLogs++ < 12) Log("gore: gib piece landed at %.2f %.2f %.2f after %u ms - splat", p[0], p[1], p[2], now - b.start);
                        drop = true;
                    }
                }
            }
        } __except (1) { drop = true; }
        if (drop) { g_bleed[i] = g_bleed[--g_bleedN]; continue; }
        ++i;
    }
}
// ---- v1.68 (user, Deck screens Nov 24: "the gib pieces were floating above the ground"). RETAIL: a spawned piece
// (0x4AE090 -> object create 0x4ADAA0 -> physics setup 0x4B5E30) gets a BOX body with the model's box sides, but
// every side under 0.30 m is forced UP to 0.30 m ([0x5F56B8]; a ball shape: radius at least 0.15 m, [0x5F532C]) - a
// limit for props. A 7 - 12 cm gib piece sits inside a 30 cm box and rests ~15 cm above the floor (PC test: 10 - 13 cm
// above it, whatever the model's own radius). The 9 compares in 0x4B5E30 (0x4B625A ... 0x4B64B4) are pointed at our
// own two floats; while a GIB piece spawns (Hook_GibPiece) they are 0.02 m, else the game's 0.30 / 0.15.
// Always on (user: a quality fix, no switch needed).
// ---- v1.101 WOOD CHIPPER (user: pieces "clip through the side of the chipper opening instead of flying outward";
// blood on the blades). zoo1: the chipper is an entity (type 13, entity.tbl "Wood_Chipper", wood_chipper.vcm) with
// bones wcpr-root / body / wheels / gear1 / gear2 (the blades, model 0, 0.85, 0.68 and 0, 0.61, 0.83); its front
// (the feed opening) = model +z (rig: rows (0 0 1) (0 1 0) (-1 0 0) -> world -x, toward the player spot).
// The chipper death's gib triggers (Gore Patch, male_wdchp_die.rfa 134 - 203) spawn the pieces on his limbs inside
// the machine. Extended ([Gore] EnvKillBlood=1): each piece starts in the mouth of the opening and is thrown out
// (velocity set a few frames after the game's own), a blood spray + drops burst from the opening, and blood decals
// are painted on the blades and around the opening (body decal paint 0x52F820 on the chipper mesh, bind pose).
// Rig: [Developer] ChipperTestKey paints + sprays on the nearest chipper.
extern int g_envKillBlood;
static DWORD FindChipper(const float* at, float maxD)
{
#ifdef EC_RELEASE
    return 0;   // release 0.4.0 (user Dec 11: "leave out the woodchipper for now"): no chipper blood / pieces / splatter move
#endif
    static DWORD cached = 0;
    __try {
        if (cached && *(volatile int*)(cached + 0x10) == 13) {
            float dx = *(volatile float*)(cached + 0x1C) - at[0], dz = *(volatile float*)(cached + 0x24) - at[2];
            if (dx * dx + dz * dz < maxD * maxD) return cached;
        }
        for (int i = 0; i < 0x800; ++i) {
            DWORD o = *(volatile DWORD*)(0x76DAE8 + i * 4); if (!o || *(volatile int*)(o + 0x10) != 13) continue;
            float dx = *(volatile float*)(o + 0x1C) - at[0], dz = *(volatile float*)(o + 0x24) - at[2];
            if (dx * dx + dz * dz > maxD * maxD) continue;
            DWORD mesh = *(volatile DWORD*)(o + 0x94), skel = mesh ? *(volatile DWORD*)(mesh + 0x474) : 0;
            DWORD recs = skel ? *(volatile DWORD*)(skel + 0x50) : 0;
            if (recs && !strcmp((const char*)(recs + 0x88 * 3 + 0x6C), "wcpr-gear1")) { cached = o; return o; }
        }
    } __except (1) {}
    return 0;
}
static void ChipperToWorld(DWORD c, const float* l, float* w)
{
    const volatile float* R = (const volatile float*)(c + 0x28);
    for (int k = 0; k < 3; ++k) w[k] = l[0] * R[k] + l[1] * R[3 + k] + l[2] * R[6 + k] + *(volatile float*)(c + 0x1C + 4 * k);
}
static void ChipperDirToWorld(DWORD c, const float* l, float* w)
{
    const volatile float* R = (const volatile float*)(c + 0x28);
    for (int k = 0; k < 3; ++k) w[k] = l[0] * R[k] + l[1] * R[3 + k] + l[2] * R[6 + k];
}
static int g_chipPainted = 0;
// v1.109 (Deck 1.108: "still some [blood] outside of the walls"): wood_chipper.rxc shows WHY - the hopper funnel is
// ONE sheet with two face layers on the same vertices (normals inward, e.g. left wall (0.968 0 0.252), and outward),
// and 0x52F820 paints every triangle in its box, so each wall mark also lands on the OUTER layer. While the chipper
// is painted, the clipped polygons that 0x52ED90 leaves (vertices 44 bytes at 0xC7B210, position at +0 = mesh space;
// polygons 12 bytes at 0xC80A10: +0 vertex count, +8 vertex pointer; counts [0xC93628] / [0xC93624], both 0 before
// the call) are filtered: only faces turned toward the projection (normal . dir < -0.08) stay. The face normal is
// taken from the first 3 vertices (logged the first times).
static bool g_dfOn = false; static float g_dfDir[3] = { 0, 0, -1 }; static DWORD g_dfTarget = 0, g_dfRet = 0;
static int g_dfLog = 0, g_dfKept = 0, g_dfDropped = 0;
static void __cdecl DecalFacingFilter()
{
    if (!g_dfOn) return;
    __try {
        int np = *(volatile int*)0xC93624, nv = *(volatile int*)0xC93628;
        if (np <= 0 || nv <= 0 || np > 0x150 || nv > 0x2000) return;
        BYTE* vb = (BYTE*)0xC7B210; BYTE* pb = (BYTE*)0xC80A10;
        static BYTE tmp[0x2000 * 0x2C];
        int outP = 0, outV = 0;
        for (int i = 0; i < np; ++i) {
            BYTE* e = pb + i * 12; int cnt = *(int*)e; BYTE* v = *(BYTE**)(e + 8);
            if (cnt < 3 || v < vb || v + cnt * 0x2C > vb + nv * 0x2C) { continue; }
            float* a = (float*)v; float* b = (float*)(v + 0x2C); float* c = (float*)(v + 0x58);
            float u[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] }, w[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
            float n[3] = { u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0] };
            float l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]); if (l < 1e-9f) continue;
            for (int k = 0; k < 3; ++k) n[k] /= l;
            // the mesh vertex has no normal (+0xC is a constant 1 0 0); the corner order gives the front side
            // (Direct3D: clockwise = front, so (b - a) x (c - a) points out of the front face)
            float dot = n[0] * g_dfDir[0] + n[1] * g_dfDir[1] + n[2] * g_dfDir[2];
            if (g_dfLog < 12) { ++g_dfLog; Log("wood chipper paint: polygon %d/%d (%d verts) front n %.2f %.2f %.2f -> %s",
                i, np, cnt, n[0], n[1], n[2], dot < -0.08f ? "kept" : "dropped (faces away = outer layer)"); }
            if (dot >= -0.08f) { ++g_dfDropped; continue; }
            ++g_dfKept;
            memcpy(tmp + outV * 0x2C, v, cnt * 0x2C);
            BYTE* oe = pb + outP * 12;
            if (oe != e) memmove(oe, e, 12);
            *(BYTE**)(oe + 8) = vb + outV * 0x2C;
            outV += cnt; ++outP;
        }
        memcpy(vb, tmp, outV * 0x2C);
        *(volatile int*)0xC93624 = outP; *(volatile int*)0xC93628 = outV;
    } __except (1) {}
}
static __declspec(naked) void Stub_DecalClip()
{
    __asm {
        pop  eax
        mov  g_dfRet, eax
        call dword ptr [g_dfTarget]
        pushad
        call DecalFacingFilter
        popad
        jmp  dword ptr [g_dfRet]
    }
}
static void PsCall(DWORD at, void* fn);
static bool DecalFacingInstall()
{
    static int st = 0; if (st) return st > 0;
    BYTE* p = (BYTE*)0x52F86C;
    if (p[0] != 0xE8) { st = -1; Log("wood chipper: decal clip call 0x52F86C not as expected - outside blood filter off"); return false; }
    g_dfTarget = 0x52F871 + *(int*)(p + 1);
    PsCall(0x52F86C, (void*)Stub_DecalClip); st = 1;
    Log("wood chipper: outside-blood filter installed (decal clip -> %08X)", g_dfTarget);
    return true;
}
// v1.103 (user, Deck 1.101 inside shot: "the blood looks good the way it's sprayed along the walls ... all 4 walls
// would be great", but not on the outside). 0x52F820 has NO facing test: it takes every triangle inside a box of
// +-size around the point (u, v across, and +-size along dir with flag 1) - so a mark reaching through a wall also
// paints the outside. The hopper (from wood_chipper.rxc vertices, model space) is a funnel:
//   back at z 1.036: x -0.353 .. 0.299, y 0.466 .. 1.035     front inner lip at z 1.669: x -0.500 .. 0.440, y 0.602 .. 1.328
//   outer casing x -0.547 / 0.493, top 1.367 (>= 15 cm outside the side / top walls for z <= 1.5).
// Each wall mark is aimed straight into its wall with the box ending 1.5 cm past the inner surface, centres kept at
// z 1.12 .. 1.36 so the box never reaches the front frame (z 1.566). Plus the blades (aimed into the machine).
static void HopperWall(int wall, float t, float along, float* pos, float* dir)
{
    const float z0 = 1.036f, z1 = 1.669f;
    float z = z0 + t * (z1 - z0);
    float xL = -0.353f + t * (-0.500f + 0.353f), xR = 0.299f + t * (0.440f - 0.299f);
    float yB = 0.466f + t * (0.602f - 0.466f), yT = 1.035f + t * (1.328f - 1.035f);
    float d[3];
    switch (wall) {
    case 0:  pos[0] = xL; pos[1] = yB + along * (yT - yB); d[0] = -1; d[1] = 0; d[2] = -0.232f; break;   // left
    case 1:  pos[0] = xR; pos[1] = yB + along * (yT - yB); d[0] = 1;  d[1] = 0; d[2] = -0.223f; break;   // right
    case 2:  pos[1] = yT; pos[0] = xL + along * (xR - xL); d[0] = 0;  d[1] = 1; d[2] = -0.463f; break;   // top
    default: pos[1] = yB; pos[0] = xL + along * (xR - xL); d[0] = 0;  d[1] = -1; d[2] = 0.215f; break;   // bottom
    }
    pos[2] = z;
    float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    for (int k = 0; k < 3; ++k) dir[k] = d[k] / l;
}
static void ChipperPaint(DWORD c, int amount)            // amount = marks this time
{
    // v1.109 (Deck 1.108: "still could use more blood overall and on the blades"): with the outer layer filtered out
    // (DecalFacingFilter) the marks can be bigger and reach the whole funnel. Half the marks are blades (0.17, both
    // rows), half are wall streaks anywhere on the 4 funnel walls (z 1.08 .. 1.58, aimed into the machine so the blood
    // stretches along the wall). The straight chute behind the blades (walls parallel to z) is dropped by the filter.
    DWORD mesh = 0; __try { mesh = *(volatile DWORD*)(c + 0x94); } __except (1) {}
    if (!mesh || !DecalRoom(0.9f, amount + 4)) return;
    if (!DecalFacingInstall()) return;                       // never paint the outside
    static int wallTurn = 0, bladeTurn = 0;
    int n = 0;
    g_dfOn = true; g_dfDir[0] = 0; g_dfDir[1] = 0; g_dfDir[2] = -1;
    for (int i = 0; i < amount; ++i) {
        float x, y, z, sz;
        int tex;
        if (((g_chipPainted + i) & 1) == 0) {                                       // blades
            bool upper = (bladeTurn++ & 1) == 0;
            x = Jit(0.14f); y = upper ? 0.82f + Jit(0.04f) : 0.64f + Jit(0.04f); z = upper ? 0.74f : 0.88f; sz = 0.17f;
            tex = (bladeTurn & 2) ? TX_DENSE : TX_SPLASH;
        } else {                                                                     // funnel walls
            const float zc = 1.08f + (rand() % 1000) / 1000.0f * 0.50f, t = (zc - 1.036f) / (1.669f - 1.036f);
            float xL = -0.353f + t * (-0.500f + 0.353f), xR = 0.299f + t * (0.440f - 0.299f);
            float yB = 0.466f + t * (0.602f - 0.466f), yT = 1.035f + t * (1.328f - 1.035f);
            float u = (rand() % 1000) / 1000.0f;
            switch (wallTurn++ % 4) {
            case 0:  x = xL + 0.05f; y = yB + 0.06f + u * (yT - yB - 0.12f); break;               // left
            case 1:  x = xR - 0.05f; y = yB + 0.06f + u * (yT - yB - 0.12f); break;               // right
            case 2:  y = yT - 0.05f; x = xL + 0.06f + u * (xR - xL - 0.12f); break;               // ceiling
            default: y = yB + 0.05f; x = xL + 0.06f + u * (xR - xL - 0.12f); break;               // floor
            }
            z = zc; sz = 0.15f;
            tex = (rand() % 3) ? TX_STREAK : TX_SPLASH;
        }
        n += PaintLocal(SpatTex(tex), mesh, x, y, z, 0, 0, -1, sz, 1);
    }
    g_dfOn = false;
    g_chipPainted += amount;
    static int nl = 0; if (nl++ < 12) Log("wood chipper: %d of %d blood marks painted (blades + funnel walls, %d so far; faces kept %d, outer faces dropped %d)", n, amount, g_chipPainted, g_dfKept, g_dfDropped);
}
static void ChipperSpray(DWORD c)
{
    __try {
        float mouth[3] = { 0, 0.80f, 1.30f }, w[3]; ChipperToWorld(c, mouth, w);   // v1.102: at the opening
        if (g_spurtId == -2) { g_spurtId = *(volatile int*)0x6B6A04; if (g_spurtId <= 0) g_spurtId = ((int (__cdecl*)(const char*))0x40E440)("blood_spray"); }
        if (g_spurtId > 0) ((int (__cdecl*)(int, DWORD, DWORD, DWORD, DWORD, DWORD, int, DWORD))0x40E5C0)(g_spurtId, *(volatile DWORD*)(c + 0x98), (DWORD)w, c + 0x28, 0, 0xFFFFFFFF, -1, 0xFFFFFFFF);
        // v1.109 (Deck 1.108: "more blood overall"): a second spray a little higher / to the side
        float m2[3] = { Jit(0.15f), 0.95f, 1.45f }, w2[3]; ChipperToWorld(c, m2, w2);
        if (g_spurtId > 0) ((int (__cdecl*)(int, DWORD, DWORD, DWORD, DWORD, DWORD, int, DWORD))0x40E5C0)(g_spurtId, *(volatile DWORD*)(c + 0x98), (DWORD)w2, c + 0x28, 0, 0xFFFFFFFF, -1, 0xFFFFFFFF);
        float f[3] = { Jit(0.25f), 0.30f, 1.95f + Jit(0.15f) }, fw[3]; ChipperToWorld(c, f, fw);   // v1.105: low, just in front of the frame (z 1.68) - the ground blood under the opening
        if (DropMakersFree() > 3) FreeDrops(fw, 8, 16);       // v1.109: 6, 12 -> 8, 16
    } __except (1) {}
}
struct ChipLaunch { DWORD obj; int frames; float v[3]; DWORD t0; float gy; };   // v1.109: t0 / gy = gravity flight
static ChipLaunch g_chipL[12]; static int g_chipLN = 0;
static DWORD g_lastGibArgs[21]; static bool g_haveGibArgs = false;   // v1.107 rig
static void ChipperMouthPos(DWORD c, float* w); static bool ChipperPiece(DWORD piece, DWORD c); static void GibPhysSmall(bool on);
// ---- v1.113 rig diagnostic (user, Nov 27: zoo1 "gib pieces had disappeared by the time I went back to the start and
// eventually bodies did too"; Deck log: 28 of 37 pieces gone before their 60 s, corpses never more than 2):
// [Developer] DestroyLog=1 hooks the object delete 0x4A9230 (sets obj +0x84 |= 2) and logs caller / type / distance /
// room, first time per (caller, type) and every corpse / piece type afterwards (capped).
static void PatchJmpOrCall(DWORD at, BYTE op, void* to, int total);
static void PatchByte(DWORD at, BYTE expect, BYTE val, const char* what);
// v1.168: how many dead bodies stay drawn. The game fades the OLDEST body whenever more than 10 are drawn at once
// (0x412980 every frame: 0x4129D1 cmp edi,10 / pop ebx / 0x4129D5 jle). Game = 10, 20 / 30 = that number (imm8 at
// 0x4129D3), All = jle -> jmp (never; was v1.114 BodiesStay=1). The 64-body pool limit (0x41409A) is unchanged.
static int g_bodiesKept = 3;
static const int kBodiesKept[4] = { 10, 20, 30, 0 };
static void BodiesApply()
{
    static int state = 0, applied = -1;                    // state 1 = bytes as expected
    volatile BYTE* b = (volatile BYTE*)0x4129D1;
    if (state == 0) {
        state = (b[0] == 0x83 && b[1] == 0xFF && b[3] == 0x5B && (b[4] == 0x7E || b[4] == 0xEB) && b[5] == 0x39) ? 1 : 2;
        if (state == 2) Log("limits: bodies kept - 0x4129D1 not as expected, left alone");
    }
    int k = (g_bodiesKept >= 0 && g_bodiesKept <= 3) ? g_bodiesKept : 3;
    if (state != 1 || k == applied) return;
    BYTE imm = k == 3 ? 10 : (BYTE)kBodiesKept[k], jcc = k == 3 ? 0xEB : 0x7E;
    DWORD old;
    if (VirtualProtect((LPVOID)0x4129D1, 6, PAGE_EXECUTE_READWRITE, &old)) {
        b[2] = imm; b[4] = jcc;
        VirtualProtect((LPVOID)0x4129D1, 6, old, &old);
        FlushInstructionCache(GetCurrentProcess(), (LPCVOID)0x4129D1, 6);
        applied = k;
        if (k == 3) Log("limits: bodies kept = all (no fade of the oldest body; 64-body pool limit unchanged)");
        else Log("limits: bodies kept = %d (the oldest fades once more than %d are on screen%s)", imm, imm, k == 0 ? ", the game's own" : "");
    }
}
static DWORD g_destroyTarget = 0x4A9235; static int g_destroyLogN = 0;
static int g_destroyAll = 0, g_bodyLogN = 0;              // v1.113: DestroyLog = everything; bodies (type 6) always
static DWORD g_bodyMarked[64]; static int g_bodyMarkedN = 0;
struct DestroySeen { DWORD caller; int type; int n; };
static DestroySeen g_dSeen[64]; static int g_dSeenN = 0;
static void __cdecl DestroyRec(DWORD caller, DWORD obj)
{
    __try {
        if (!obj) return;
        int type = *(volatile int*)(obj + 0x10);
        float p[3]; for (int k = 0; k < 3; ++k) p[k] = *(volatile float*)(obj + 0x1C + 4 * k);
        DWORD pl = *(volatile DWORD*)0x6B70FC; float d = -1; DWORD proom = 0;
        if (pl) { float dx = *(volatile float*)(pl + 0x1C) - p[0], dy = *(volatile float*)(pl + 0x20) - p[1], dz = *(volatile float*)(pl + 0x24) - p[2];
                  d = sqrtf(dx * dx + dy * dy + dz * dz); proom = *(volatile DWORD*)(pl + 0x98); }
        if (type == 6) {                                        // a body: always logged (user: "eventually bodies did too")
            g_bodyMarked[g_bodyMarkedN++ & 63] = obj;
            if (g_bodyLogN++ < 40) Log("body removed by the game: corpse %08X from %08X at %.1f %.1f %.1f, %.1f m from Frank, %s room, flags84 %08X",
                obj, caller, p[0], p[1], p[2], d, *(volatile DWORD*)(obj + 0x98) == proom ? "same" : "another", *(volatile DWORD*)(obj + 0x84));
        }
        if (!g_destroyAll) return;
        int k = 0; for (; k < g_dSeenN; ++k) if (g_dSeen[k].caller == caller && g_dSeen[k].type == type) break;
        bool fresh = k == g_dSeenN; if (fresh && g_dSeenN < 64) { g_dSeen[g_dSeenN].caller = caller; g_dSeen[g_dSeenN].type = type; g_dSeen[g_dSeenN].n = 0; ++g_dSeenN; }
        int n = k < 64 ? ++g_dSeen[k].n : 0;
        if (g_destroyLogN < 400 && (fresh || n <= 20)) {
            ++g_destroyLogN;
            Log("destroy: obj %08X type %d from %08X (#%d of this kind) at %.1f %.1f %.1f, %.1f m from Frank, room %08X (Frank's %08X), flags84 %08X",
                obj, type, caller, n, p[0], p[1], p[2], d, *(volatile DWORD*)(obj + 0x98), proom, *(volatile DWORD*)(obj + 0x84));
        }
    } __except (1) {}
}
static __declspec(naked) void Hook_Destroy()
{
    __asm {
        pushad
        push dword ptr [esp + 0x24]
        push dword ptr [esp + 0x24]
        call DestroyRec
        add  esp, 8
        popad
        push esi
        mov  esi, dword ptr [esp + 8]
        jmp  dword ptr [g_destroyTarget]
    }
}
// bodies freed by the game's type switch 0x4AB610 (type 6 -> 0x411D70 at 0x4AB631) without a 0x4A9230 request
static DWORD g_corpseFreeTarget = 0x411D70;
static void __cdecl CorpseFreeRec(DWORD obj, DWORD via)
{
    for (int i = 0; i < 64; ++i) if (g_bodyMarked[i] == obj) return;
    // v1.114: who called the free (0x4AB610's return address): 0x4140B2 = the 64-body limit (oldest body makes room),
    // 0x4AD0E2 = the per-frame delete loop (explosion / env-kill delete flag), 0x4ACB5A / 0x4ACABC / 0x4AB982 = level unload
    const char* why = via == 0x4140B2 ? "64-body limit" : via == 0x4AD0E2 ? "delete flag (explosion / interrogation)" :
                      (via == 0x4ACB5A || via == 0x4ACABC || via == 0x4AB982) ? "level unload / reload" : "?";
    __try { if (g_bodyLogN++ < 40) Log("body removed by the game: corpse %08X freed directly (no delete request) via %08X = %s, %d bodies, at %.1f %.1f %.1f",
        obj, via, why, *(volatile int*)0x6B6A14, *(volatile float*)(obj + 0x1C), *(volatile float*)(obj + 0x20), *(volatile float*)(obj + 0x24)); } __except (1) {}
}
static __declspec(naked) void Stub_CorpseFree()
{
    __asm {
        pushad
        push dword ptr [esp + 0x2C]                      // v1.114: return address of 0x4AB610's caller
        push dword ptr [esp + 0x28]                      // the body (0x24 + the push above)
        call CorpseFreeRec
        add  esp, 8
        popad
        jmp  dword ptr [g_corpseFreeTarget]
    }
}
static void DestroyLogInstall()
{
    static bool done = false; if (done) return; done = true;
    char ini[MAX_PATH]; snprintf(ini, sizeof(ini), "%s\\ExtendedCut.ini", g_dir);
    g_destroyAll = GetPrivateProfileIntA("Developer", "DestroyLog", 0, ini) ? 1 : 0;
    if (memcmp((void*)0x4A9230, "\x56\x8B\x74\x24\x08", 5)) { Log("destroy log: 0x4A9230 not as expected"); return; }
    PatchJmpOrCall(0x4A9230, 0xE9, (void*)Hook_Destroy, 5);
    BYTE* c = (BYTE*)0x4AB631;
    if (c[0] == 0xE8 && 0x4AB636 + *(int*)(c + 1) == 0x411D70) PatchJmpOrCall(0x4AB631, 0xE8, (void*)Stub_CorpseFree, 5);
    Log("destroy log: %s (object deletes 0x4A9230; bodies always logged, max 40 lines)", g_destroyAll ? "everything" : "bodies only");
    // v1.114: [Gore] BodiesStay=1 - the game fades the OLDEST body of the level (5 s fade) whenever more than 10 bodies are
    // drawn at once (0x412980 every frame, any game mode: 0x4129D1 cmp edi,10 / 0x4129D5 jle). That is the zoo1 "bodies
    // disappeared". jle -> jmp: never. The 64-body pool limit (0x41409A, oldest body makes room) stays as it is.
    // v1.168: [Gore] BodiesKept 0 Game (10) / 1 20 / 2 30 / 3 All - menu HUD & Display -> Performance. Old BodiesStay read.
    int kept = GetPrivateProfileIntA("Gore", "BodiesKept", -1, ini);
    if (kept < 0 || kept > 3) kept = GetPrivateProfileIntA("Gore", "BodiesStay", 1, ini) ? 3 : 0;
    g_bodiesKept = kept;
    BodiesApply();
}
static void ChipperTick()
{
    for (int i = 0; i < g_chipLN; ) {
        ChipLaunch& L = g_chipL[i];
        __try {
            DWORD phys = *(volatile DWORD*)(L.obj + 0x234);
            // v1.109 (Deck 1.108: "the gibs ... float quite a bit" - in the air 1.4 - 3.5 s; the game's gib physics is
            // slow, even head-height pieces take 1 - 2 s): the piece flies on OUR ballistic path - v0 + 9.8 m/s2 down -
            // until it is near the ground (chipper base + 0.25 m) or after 1.6 s, then the game's physics takes over.
            float t = (GetTickCount() - L.t0) / 1000.0f, py = *(volatile float*)(L.obj + 0x20);
            if (t > 1.6f || (t > 0.12f && py < L.gy + 0.25f)) L.frames = 0;
            else if (phys) { static float v[3]; v[0] = L.v[0]; v[1] = L.v[1] - 9.8f * t; v[2] = L.v[2];
                        ((void (__fastcall*)(DWORD, DWORD, float*))0x53FFA0)(phys, 0, v);
                        // v1.105 (Deck 1.104: pieces landed back by / on the chipper): the head chunks set BOTH
                        v[0] = L.v[0]; v[1] = L.v[1] - 9.8f * t; v[2] = L.v[2];
                        ((void (__fastcall*)(DWORD, DWORD, float*))0x53FE40)(phys, 0, v); }
        } __except (1) { L.frames = 0; }
        if (L.frames <= 0) {
            static int fl = 0; if (fl++ < 12) Log("wood chipper: piece %08X flight done after %u ms", L.obj, GetTickCount() - L.t0);
            g_chipL[i] = g_chipL[--g_chipLN]; continue; }
        ++i;
    }
    static int vk = -1;
    if (vk < 0) { char ini[MAX_PATH], kn[32]; snprintf(ini, MAX_PATH, "%s\\ExtendedCut.ini", g_dir);
                  GetPrivateProfileStringA("Developer", "ChipperTestKey", "", kn, sizeof(kn), ini);
                  for (char* q = kn; *q; ++q) if (*q == ';' || *q == ' ') { *q = 0; break; }
                  Target t = ParseTarget(kn); vk = kn[0] && t.kind == T_KEY ? t.value : 0; }
    static bool was = false;
    bool k = vk && (GetAsyncKeyState(vk) & 0x8000);
    if (k && !was) {
        __try { DWORD pl = *(volatile DWORD*)0x6B70FC; float pp[3] = { 0, 0, 0 };
            if (pl) for (int q = 0; q < 3; ++q) pp[q] = *(volatile float*)(pl + 0x1C + 4 * q);
            DWORD c = pl ? FindChipper(pp, 8.0f) : 0;
            if (c) { ChipperPaint(c, 6); ChipperSpray(c); Log("wood chipper: test key - painted + spray (chipper %08X)", c);
                if (g_haveGibArgs) {                       // v1.107 rig: a copy of the last gib piece, spawned at the opening
                    DWORD a[21]; memcpy(a, g_lastGibArgs, sizeof(a)); float w[3]; ChipperMouthPos(c, w);
                    a[1] = *(DWORD*)&w[0]; a[2] = *(DWORD*)&w[1]; a[3] = *(DWORD*)&w[2];
                    GibPhysSmall(false);
                    DWORD r = ((GibSpawn_t)0x4AE090)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15], a[16], a[17], a[18], a[19], a[20]);
                    if (r) { ChipperPiece(r, c); BleedTrack(r); }
                    Log("wood chipper: test key - test piece %08X", r);
                } }
            else Log("wood chipper: test key - no chipper within 8 m"); } __except (1) {}
    }
    was = k;
}
// v1.107: the spawn point for a chipper's gib piece - just outside the opening (frame z 1.566 .. 1.677)
static void ChipperMouthPos(DWORD c, float* w)
{
    float mouth[3] = { Jit(0.12f), 0.85f + Jit(0.08f), 1.50f }; ChipperToWorld(c, mouth, w);
}
// a gib piece just spawned at a chipper's opening: queue the throw, paint, spray
static bool ChipperPiece(DWORD piece, DWORD c)
{
    if (!piece || !c) return false;
    __try {
        // v1.109: less up (1.8 -> 1.1), a bit more out - with real gravity they land 1.5 - 2.5 m out in about 0.6 s
        float lv[3] = { Jit(0.4f), 1.1f + Jit(0.4f), 3.4f + Jit(0.8f) }, wv[3]; ChipperDirToWorld(c, lv, wv);   // out, up, little side
        if (g_chipLN < 12) { ChipLaunch& L = g_chipL[g_chipLN++]; L.obj = piece; L.frames = 1; L.v[0] = wv[0]; L.v[1] = wv[1]; L.v[2] = wv[2];
                             L.t0 = GetTickCount(); L.gy = *(volatile float*)(c + 0x20); }
        ChipperPaint(c, 6); ChipperSpray(c);                 // v1.109: 4 -> 6 marks per piece
        static int nl = 0; if (nl++ < 12) Log("wood chipper: piece %08X spawned at the opening (%.2f %.2f %.2f), thrown %.1f %.1f %.1f", piece,
            *(volatile float*)(piece + 0x1C), *(volatile float*)(piece + 0x20), *(volatile float*)(piece + 0x24), wv[0], wv[1], wv[2]);
        return true;
    } __except (1) { return false; }
}
static float g_physBoxMin = 0.30f, g_physBallMin = 0.15f;
static int g_envGibBox = 1;   // v1.99c: [Gore] EnvKillGibBox
static void GibPhysSmall(bool on)
{
    g_physBoxMin = on ? 0.02f : 0.30f;
    g_physBallMin = on ? 0.02f : 0.15f;
}
static void PieceAgeTrack(DWORD obj);   // v1.74 (limit monitor)
static int g_gibStay = 1;               // v1.113: [Gore] GibPiecesStay
static DWORD __cdecl Hook_GibPiece(DWORD model, DWORD px, DWORD py, DWORD pz, DWORD f0, DWORD f1, DWORD f2, DWORD f3, DWORD f4,
                                   DWORD f5, DWORD f6, DWORD f7, DWORD f8, DWORD flags, DWORD k2000, DWORD kc, DWORD ten,
                                   DWORD life, DWORD zero, DWORD minus1, DWORD trail)
{
    GibSpawn_t spawn = (GibSpawn_t)0x4AE090;
    // v1.99c (user: wood chipper gib pieces "clip through the side of the chipper opening instead of flying outward"):
    // the chipper death's gib triggers (env_kills.tbl, male_wdchp_die.rfa frames 134 - 203) spawn the pieces on his
    // limbs INSIDE the machine; with the v1.68 real-size box (a few cm) they slip through its thin walls. During an
    // environment kill / interrogation the pieces keep the game's 30 cm box. [Gore] EnvKillGibBox=1 (0 = real size).
    bool envBox = false;
    __try { envBox = g_envGibBox && (*(volatile DWORD*)0x7D112C || *(volatile DWORD*)kCurrentInterrogation); } __except (1) {}
    // v1.107 (Deck 1.105: pieces still end up on the side): moving the piece object after the spawn did not move its
    // PHYSICS BODY (created inside 0x4AE090 at the given position) - it still started on his limbs inside the hopper.
    // At a wood chipper the spawn position itself is now the opening.
    {   // v1.107 rig: the last real gib spawn's arguments (ChipperTestKey throws a copy out of the opening)
        DWORD a[21] = { model, px, py, pz, f0, f1, f2, f3, f4, f5, f6, f7, f8, flags, k2000, kc, ten, life, zero, minus1, trail };
        memcpy(g_lastGibArgs, a, sizeof(a)); g_haveGibArgs = true;
    }
    DWORD chip = 0;
    if (envBox && g_envKillBlood) {
        float pp[3] = { *(float*)&px, *(float*)&py, *(float*)&pz };
        chip = FindChipper(pp, 3.0f);
        if (chip) { float w[3]; ChipperMouthPos(chip, w); px = *(DWORD*)&w[0]; py = *(DWORD*)&w[1]; pz = *(DWORD*)&w[2]; }
    }
    // v1.113 (user, zoo1: "gib pieces had disappeared by the time I went back to the start"): the game deletes a piece
    // once its lifetime is over AND it is out of view (0x4ADEE0: expiry +0x240 = now + life, then 0x512B40 = sphere
    // outside the view planes -> 0x4A9230). life 0.0 (= [0x616704]) makes the spawn set the expiry to FLT_MAX (never).
    // [Gore] GibPiecesStay=1: pieces stay for the whole level; PieceAgeTick makes room (oldest unseen piece) when the
    // physics pool gets full.
    if (g_gibStay) life = 0;
    GibPhysSmall(!envBox);                                        // v1.68: the piece's real size for its physics box
    DWORD r = spawn(model, px, py, pz, f0, f1, f2, f3, f4, f5, f6, f7, f8, flags, k2000, kc, ten, life, zero, minus1, trail);
    GibPhysSmall(false);
    PieceAgeTrack(r);                                             // v1.74
    BleedTrack(r);                                                // v1.66
    if (chip && r) ChipperPiece(r, chip);                         // v1.101 / v1.107: throw + blood
    __try {   // v1.99c diag: pieces made during an environment / prop kill (wood chipper: "clip through the side")
        static int nl = 0;
        if ((*(volatile DWORD*)0x7D112C || *(volatile DWORD*)kCurrentInterrogation) && nl < 40) { ++nl;
            Log("gib piece (env kill %08X / interrogation %08X): model %08X at %.2f %.2f %.2f, piece %08X, %s box", *(volatile DWORD*)0x7D112C,
                *(volatile DWORD*)kCurrentInterrogation, model, *(float*)&px, *(float*)&py, *(float*)&pz, r, envBox ? "game's 30 cm" : "real-size"); }
    } __except (1) {}
    if (g_headChunks <= 0) return r;
    __try {
        static DWORD headModel = 0, chunkModel = 0;
        if (!headModel) {
            headModel = ((DWORD (__cdecl*)(const char*))0x529E30)((const char*)0x6B72D0);
            // our own bigger chunk (mini.vpp limb-chunk = the arm piece x1.4) when installed, else the game's arm piece
            const char* cn = MiniHas("limb-chunk.rxm") ? "limb-chunk.rfm" : (const char*)(0x6B72D0 + 0x18);
            chunkModel = ((DWORD (__cdecl*)(const char*))0x529E30)(cn);
            Log("gore: head gib chunks - head piece model %08X (%s), chunk model %08X (%s)", headModel, (const char*)0x6B72D0,
                chunkModel, cn);
        }
        if (model != headModel || !chunkModel) return r;
        if (!g_chunkSpawnOk) return r;
        float base[3] = { *(float*)&px, *(float*)&py, *(float*)&pz };
        int made = 0;
        for (int i = 0; i < g_headChunks && i < 4; ++i) {
            float p[3] = { base[0] + ChunkRand(-0.06f, 0.06f), base[1] + ChunkRand(0.0f, 0.08f), base[2] + ChunkRand(-0.06f, 0.06f) };
            float shortLife = *(float*)&life;              // v1.73: as long as the head piece (GibPieceSeconds)
            DWORD tr = *(volatile int*)0x666DF8 < 0x30 ? trail : 0xFFFFFFFF;   // a blood trail only while effect slots are free
            GibPhysSmall(true);
            DWORD c = spawn(chunkModel, *(DWORD*)&p[0], *(DWORD*)&p[1], *(DWORD*)&p[2], f0, f1, f2, f3, f4, f5, f6, f7, f8,
                            flags, k2000, kc, ten, *(DWORD*)&shortLife, zero, minus1, tr);
            GibPhysSmall(false);
            PieceAgeTrack(c);                                     // v1.74
            if (!c) continue;
            BleedTrack(c);                                        // v1.66
            DWORD phys = *(volatile DWORD*)(c + 0x234);
            if (phys) {
                float a = ChunkRand(0.0f, 6.2832f), s = ChunkRand(0.7f, 1.8f);      // they land within ~1.5 m
                static float v[3]; v[0] = cosf(a) * s; v[1] = ChunkRand(1.0f, 2.4f); v[2] = sinf(a) * s;
                ((void (__fastcall*)(DWORD, DWORD, float*))0x53FFA0)(phys, 0, v);
                ((void (__fastcall*)(DWORD, DWORD, float*))0x53FE40)(phys, 0, v);
            }
            ++made;
        }
        if (g_chunkLogs++ < 10) Log("gore: head gib - %d extra chunk(s) thrown", made);
    } __except (1) { if (g_chunkLogs++ < 10) Log("gore: head gib chunks raised an exception"); }
    return r;
}
static void GunPoolNote(DWORD ent);
static int __cdecl CritDecide(DWORD ent, DWORD corpse)
{
    __try {                               // v1.63: the gun interrogation kill (an interrogation running, no env / prop kill)
        if (g_gunPool && *(volatile DWORD*)kCurrentInterrogation && !*(volatile DWORD*)0x7D112C) {
            int spot = *(volatile int*)(ent + 0x9D8);
            static int logs = 0;
            if (logs++ < 20) Log("gun pool: interrogation kill, hit spot %d%s", spot, spot == 5 ? " (head) - pool" : " - no pool");
            if (spot == 5) GunPoolNote(ent);
        }
    } __except (1) {}
    if (g_goreGunHeads != 3) return 0;
    __try {
        if (*(volatile int*)(ent + 0x9D8) != 5) return 0;          // not a head hit: arms / legs as in the game
        DWORD pl = *(volatile DWORD*)0x7CF804;
        if (pl && *(volatile BYTE*)(pl + 0x1F3)) return 0;          // gore cheat: the game always gibs anyway
        if (*(volatile DWORD*)0x7D112C) return 0;                   // environment / prop kill
        if (*(volatile DWORD*)kCurrentInterrogation) return 0;      // any interrogation kill (gun-to-head too)
        DWORD p = *(volatile DWORD*)0x6B70FC;
        if (p) {
            int st = *(volatile int*)(p + 0x860);
            if (st == 4 || st == 8) return 0;                       // quick kill running: its own head-gib choice
            if (*(volatile DWORD*)(p + 0x87C) == *(volatile DWORD*)(ent + 0x14)) return 0;   // quick-kill / shield victim
        }
        bool gib = (rand() % 100) < g_goreCritPct;
        if (g_critLogs++ < 60) Log("gore: head-shot kill (corpse %08X) -> %s (critical hit chance %d %%)", corpse, gib ? "CRITICAL - head gib" : "no gib", g_goreCritPct);
        return gib ? 1 : 2;
    } __except (1) { return 0; }
}
static __declspec(naked) void Stub_Crit()
{
    __asm {
        pushad
        push ebp
        push ebx
        call CritDecide
        add  esp, 8
        mov  [esp + 0x1C], eax           // pushad's eax slot
        popad
        cmp  eax, 1
        je   crit_gib
        cmp  eax, 2
        je   crit_none
        mov  eax, [ebx + 0x9D8]          // the game's code below uses eax = gib spot
        mov  ecx, [ebx + 0x9D0]          // the replaced instruction
        push 0x4148FD
        ret
    crit_gib:
        push 0x414989
        ret
    crit_none:
        push 0x41492D
        ret
    }
}
static __declspec(naked) void Wrap_Gib()
{
    __asm {
        pop  dword ptr [g_gibRet]        // the caller's return address (0x411870 is not re-entered)
        mov  eax, [esp]
        mov  dword ptr [g_gibType], eax
        mov  eax, [esi + 0x5DC]
        mov  dword ptr [g_gibHeadBefore], eax
        pushad
        push dword ptr [g_gibType]
        push dword ptr [g_gibRet]
        call GunfireHeadSkip
        add  esp, 8
        mov  [esp + 0x1C], eax           // pushad's eax slot
        popad
        test eax, eax
        jnz  skipgib
        mov  eax, 0x411870
        call eax                         // arguments are where the gib function expects them; esi = corpse
        pushad
        push esi
        call AfterGib
        add  esp, 4
        popad
        push dword ptr [g_gibRet]
        ret
    skipgib:
        xor  eax, eax
        push dword ptr [g_gibRet]
        ret
    }
}

// G4b: the gunfire body mark (0x41F4C1: blood_hit01, 2.5-5 cm, current pose). Bigger = x2.5, Heavy = x3 plus a
// blood splat around the hit. Extra decals only while the decal memory is below 85 % and 64+ records are free
// (so quick-kill / kill decals always find room); otherwise the normal mark.
static int g_bulletLogs = 0;
static int __cdecl Hook_BulletMark(DWORD tex, DWORD mesh, DWORD pos, DWORD dir, DWORD size, DWORD flag)
{
    if (g_goreBullet <= 0) { ((Paint_t)0x52F820)(tex, mesh, pos, dir, size, flag); return 0; }
    float s; memcpy(&s, &size, 4);
    bool room = DecalRoom(0.85f, 64);
    // v0.45: 3 = Normal + splat (the normal mark, plus a 5-9 cm blood splat around it)
    float k = !room ? 1.0f : (g_goreBullet == 1 ? 2.5f : g_goreBullet == 2 ? 3.0f : 1.0f);
    float s2 = s * k; DWORD sz; memcpy(&sz, &s2, 4);
    bool splat = room && g_goreBullet >= 2;
    __try {
        ((Paint_t)0x52F820)(tex, mesh, pos, dir, sz, flag);
        if (splat) {
            float sp = g_goreBullet == 2 ? 0.08f + (rand() % 61) / 1000.0f    // Heavy: 8-14 cm splat
                                         : 0.05f + (rand() % 41) / 1000.0f;   // Normal + splat: 5-9 cm
            DWORD ss; memcpy(&ss, &sp, 4);
            // v0.46: pick from the game's spatter set: splats (most), the spray streak (1 in 4)
            static const int kSplats[] = { 0, 1, 2, 4, 6, 7, 8, 11 };
            int t = (rand() % 4 == 0) ? TX_STREAK : kSplats[rand() % 8];
            ((Paint_t)0x52F820)(SpatTex(t), mesh, pos, dir, ss, flag);
            if (rand() % 5 == 0) {   // now and then blood running down under the hit (mesh space: y up)
                float p2[3]; memcpy(p2, (void*)pos, 12); p2[1] -= sp * 0.6f;
                float sd = sp * 0.8f; DWORD sds; memcpy(&sds, &sd, 4);
                ((Paint_t)0x52F820)(SpatTex(TX_DRIP), mesh, (DWORD)p2, dir, sds, flag);
            }
        }
    } __except (1) { Log("gore: bullet mark paint raised an exception - skipped"); }
    if (g_decalDiag && g_bulletLogs++ < 200)
        Log("gore: bullet mark %.3f -> %.3f%s (decal memory %u of %u KB, %d records free)", s, s2,
            splat ? " + splat" : (room ? "" : " (memory low: normal size)"), ArenaUsed() / 1024, ArenaLimit() / 1024, FreeDecalRecords());
    return 0;
}

// ---------------------------------------------------------------- v0.46: per-kill wound marks (non-gun quick kills)
// 0x4CDA33 (mov eax,[0x7D1130]) starts the quick kill's one table decal (grab-finish, victim entity = ebx, mesh
// ebx+0x94, bind pose flag 1). For the kills below we paint our own marks instead and skip to 0x4CDB03.
// Kill = the victim's current action anim: 0x418D00(entity, [entity+0x828]) -> anim slot (same as corpse creation).
static int g_goreKillWounds = 1;   // [Gore] KillWounds
// v0.86: ONE switch for ALL blood / gore the Extended Cut adds to environmental quick kills AND environmental
// interrogations (user Nov 20: every remastered one goes under it). So far: meat hook (marks, spray,
// drip, pool; semi trailer: kick blood; later ones go here too). [Gore] EnvKillBlood 0 = Original, 1 = Extended
int g_envKillBlood = 1;
struct WMark { int tex; float x, y, z, dx, dy, dz, size; int ms; };   // v0.47: ms = delay after the kill's blood moment / start
struct KillMarks { const char* anim; const char* name; WMark m[12]; };
// mesh space, bind pose: y up, +z = the thug's front, +x = his right. Torso front ~ +0.13, back ~ -0.13,
// face ~ +0.10, top of head ~ 1.80, chin underside ~ 1.55. Start points sit outside, the ray points in.
static const KillMarks kKillMarks[] = {
    // v0.48.2: spots back to v0.47.2 (the author's placement), hit times from the v0.48 animation check
    { "melee:quick_kill_1", "knife into lower back (back -> stomach)", {
        { TX_HIT, 0, 1.10f, -0.17f, 0, 0, 1, 0.05f, 433 }, { TX_RND, 0, 1.10f, -0.25f, 0, 0, 1, 0.14f, 433 },
        { TX_DRIP, 0, 1.01f, -0.25f, 0, 0, 1, 0.12f, 700 }, { TX_STREAK, 0, 1.10f, 0.26f, 0, 0, -1, 0.15f, 433 },
        { TX_DRIP, 0, 1.01f, 0.25f, 0, 0, -1, 0.11f, 700 } } },
    { "melee:quick_kill_2", "knife to back of head, out the face (unarmed)", {
        { TX_HIT, 0, 1.66f, -0.12f, 0, 0, 1, 0.05f, 550 }, { TX_RND, 0, 1.65f, -0.14f, 0, 0, 1, 0.10f, 550 },
        { TX_STREAK, 0, 1.65f, 0.15f, 0, 0, -1, 0.11f, 560 }, { TX_DRIP, 0, 1.57f, 0.15f, 0, 0, -1, 0.08f, 800 } } },
    { "rifle:quick_kill_6", "rifle: knife to head from behind (right temple -> left temple)", {
        { TX_HIT, 0.12f, 1.66f, 0.02f, -1, 0, 0, 0.05f, 567 }, { TX_RND, 0.14f, 1.65f, 0.02f, -1, 0, 0, 0.10f, 567 },
        { TX_STREAK, -0.15f, 1.66f, 0.02f, 1, 0, 0, 0.12f, 580 }, { TX_DRIP, -0.15f, 1.58f, 0, 1, 0, 0, 0.09f, 800 } } },
    { "melee:quick_kill_3", "knife into liver (stomach -> back)", {
        { TX_HIT, 0.07f, 1.08f, 0.17f, 0, 0, -1, 0.05f, 1000 }, { TX_RND, 0.07f, 1.08f, 0.25f, 0, 0, -1, 0.14f, 1000 },
        { TX_DRIP, 0.07f, 0.99f, 0.24f, 0, 0, -1, 0.12f, 1300 }, { TX_STREAK, 0.07f, 1.08f, -0.26f, 0, 0, 1, 0.15f, 1000 } } },
    { "melee:quick_kill_4", "slit throat (melee)", {
        { TX_SMEAR, 0, 1.53f, 0.10f, 0, 0, -1, 0.09f, 1400 }, { TX_RND, 0, 1.52f, 0.07f, 0, 0, -1, 0.07f, 1400 },
        { TX_DENSE, 0, 1.50f, 0.09f, 0, 0, -1, 0.06f, 1420 }, { TX_DRIP, 0, 1.45f, 0.13f, 0, 0, -1, 0.10f, 1700 } } },
    { "rifle:quick_kill_4", "slit throat (rifle)", {
        { TX_SMEAR, 0, 1.53f, 0.10f, 0, 0, -1, 0.09f, 1400 }, { TX_RND, 0, 1.52f, 0.07f, 0, 0, -1, 0.07f, 1400 },
        { TX_DENSE, 0, 1.50f, 0.09f, 0, 0, -1, 0.06f, 1420 }, { TX_DRIP, 0, 1.45f, 0.13f, 0, 0, -1, 0.10f, 1700 } } },
    { "melee:quick_kill_5", "jam nose into brain (more blood on the nose)", {
        { TX_HIT, 0, 1.63f, 0.13f, 0, 0, -1, 0.04f, 633 }, { TX_DENSE, 0, 1.63f, 0.14f, 0, 0, -1, 0.07f, 633 },
        { TX_RND, 0, 1.62f, 0.15f, 0, 0, -1, 0.08f, 633 }, { TX_DRIP, 0, 1.57f, 0.14f, 0, 0, -1, 0.08f, 800 },
        { TX_DRIP, 0.02f, 1.55f, 0.14f, 0, 0, -1, 0.07f, 900 } } },
    { "pistol:quick_kill_2", "pistol butt shot (butt -> front)", {
        { TX_HIT, 0, 0.95f, -0.15f, 0, 0, 1, 0.05f, 1267 }, { TX_DENSE, 0, 0.95f, -0.22f, 0, 0, 1, 0.14f, 1267 },
        { TX_DRIP, 0, 0.86f, -0.22f, 0, 0, 1, 0.12f, 1500 }, { TX_STREAK, 0, 0.92f, 0.22f, 0, 0, -1, 0.15f, 1280 },
        { TX_RND, 0, 0.92f, 0.26f, 0, 0, -1, 0.17f, 1280 } } },
    { "pistol:quick_kill_3", "pistol chest shot (chest -> back)", {
        { TX_HIT, 0, 1.28f, 0.17f, 0, 0, -1, 0.05f, 600 }, { TX_DENSE, 0, 1.28f, 0.27f, 0, 0, -1, 0.16f, 600 },
        { TX_DRIP, 0, 1.18f, 0.25f, 0, 0, -1, 0.13f, 900 }, { TX_STREAK, 0, 1.30f, -0.28f, 0, 0, 1, 0.18f, 610 },
        { TX_RND, 0, 1.26f, -0.30f, 0, 0, 1, 0.20f, 610 } } },
    { "pistol:quick_kill_4", "pistol groin shot (more blood)", {
        { TX_HIT, 0, 0.92f, 0.14f, 0, 0, -1, 0.05f, 1400 }, { TX_DENSE, 0, 0.92f, 0.24f, 0, 0, -1, 0.15f, 1400 },
        { TX_SPLASH, 0.02f, 0.95f, 0.26f, 0, 0, -1, 0.17f, 1400 }, { TX_DRIP, 0, 0.84f, 0.22f, 0, 0, -1, 0.12f, 1650 } } },
    { "shotgun:quick_kill_4", "shotgun jab + stomach shot (big, out the back)", {
        { TX_DENSE, 0, 1.10f, 0.32f, 0, 0, -1, 0.26f, 1900 }, { TX_SPLASH, 0, 1.12f, 0.30f, 0, 0, -1, 0.22f, 1900 },
        { TX_DRIP, 0, 1.00f, 0.28f, 0, 0, -1, 0.18f, 1900 }, { TX_STREAK, 0, 1.12f, -0.32f, 0, 0, 1, 0.26f, 1900 },
        { TX_DENSE, 0, 1.10f, -0.30f, 0, 0, 1, 0.22f, 1900 } } },
    { "pistol:quick_kill_7", "pistol overhead smash (face)", {
        { TX_DENSE, 0, 1.65f, 0.15f, 0, 0, -1, 0.13f, 1500 }, { TX_SPLASH, 0.02f, 1.62f, 0.15f, 0, 0, -1, 0.11f, 1500 } } },
    { "rifle:quick_kill_2", "rifle: toss gun, stab face (mouth / chin)", {   // v0.48.2: user - mouth / chin, not the neck
        { TX_HIT, 0, 1.58f, 0.13f, 0, 0, -1, 0.04f, 1800 }, { TX_STREAK, 0, 1.58f, 0.14f, 0, 0, -1, 0.08f, 1800 },
        { TX_RND, 0, 1.555f, 0.13f, 0, 0, -1, 0.06f, 1800 }, { TX_DRIP, 0, 1.52f, 0.14f, 0, 0, -1, 0.08f, 2200 } } },
    { "rifle:quick_kill_5", "rifle: knife to top of head (front)", {
        // v0.48.4: crown is at ~1.77 (animation check); the old 1.88 / 1.90 starts with a short depth box missed it
        { TX_HIT, 0, 1.81f, 0.03f, 0, -1, 0, 0.05f, 867 }, { TX_RND, 0, 1.82f, 0.03f, 0, -1, 0, 0.10f, 867 },
        { TX_DENSE, 0.01f, 1.81f, 0.02f, 0, -1, 0, 0.07f, 867 },
        { TX_RND, 0, 1.73f, 0.14f, 0, 0, -1, 0.08f, 867 }, { TX_RND, 0, 1.48f, 0.07f, 0, 1, 0, 0.07f, 867 } } },
    { "rifle:quick_kill_7", "rifle: knife through gullet (under chin + mouth)", {
        { TX_HIT, 0, 1.50f, 0.07f, 0, 1, 0, 0.05f, 833 }, { TX_RND, 0, 1.49f, 0.07f, 0, 1, 0, 0.08f, 833 },
        { TX_RND, 0, 1.58f, 0.14f, 0, 0, -1, 0.05f, 833 }, { TX_DRIP, 0, 1.53f, 0.14f, 0, 0, -1, 0.07f, 833 } } },
    { "rifle:quick_kill_10", "rifle double bash (face)", {
        { TX_RND, 0, 1.64f, 0.15f, 0, 0, -1, 0.11f, 1950 }, { TX_DENSE, 0.01f, 1.63f, 0.15f, 0, 0, -1, 0.08f, 1950 } } },
    { "rifle:quick_kill_11", "rifle baseball swing (big face)", {
        { TX_DENSE, 0.03f, 1.64f, 0.15f, 0, 0, -1, 0.14f, 800 }, { TX_SPLASH, -0.02f, 1.62f, 0.15f, 0, 0, -1, 0.12f, 800 } } },
    { "shotgun:quick_kill_5", "shotgun: legs + head bash (big face)", {
        { TX_DENSE, 0.02f, 1.64f, 0.15f, 0, 0, -1, 0.14f, 1867 }, { TX_SPLASH, -0.02f, 1.62f, 0.15f, 0, 0, -1, 0.12f, 1867 } } },
    { "flamethrower:quick_kill_1", "flamethrower canister bash (back of head)", {
        { TX_DENSE, 0, 1.68f, -0.16f, 0, 0, 1, 0.12f, 1630 }, { TX_DRIP, 0, 1.58f, -0.15f, 0, 0, 1, 0.09f, 1900 } } },
    // v0.47: Slaughter Mode (times = victim animation frames x 33 ms from the START of the kill; analysis Nov 9)
    { "slaughter mode:quick_kill_1", "Slaughter 1: punch to face (knife tip in the chest; head gibs)", { { TX_HIT, 0, 1.46f, 0.16f, 0, 0, -1, 0.05f, 400 }, { TX_RND, 0, 1.46f, 0.22f, 0, 0, -1, 0.08f, 400 } } },
    { "slaughter mode:quick_kill_2", "Slaughter 2: uppercut (knife tip at the collar; head gibs)", { { TX_HIT, -0.1f, 1.62f, 0.04f, 0, -1, 0, 0.05f, 400 }, { TX_RND, -0.1f, 1.57f, 0.16f, 0, 0, -1, 0.07f, 400 } } },
    { "slaughter mode:quick_kill_3", "Slaughter 3: grab + toss backward (knives in the chest, back hits the ground)", { { TX_HIT, 0.07f, 1.38f, 0.16f, 0, 0, -1, 0.05f, 200 }, { TX_RND, 0.07f, 1.38f, 0.21f, 0, 0, -1, 0.08f, 200 }, { TX_HIT, -0.11f, 1.41f, 0.14f, 0, 0, -1, 0.05f, 800 }, { TX_RND, -0.11f, 1.41f, 0.19f, 0, 0, -1, 0.08f, 800 }, { TX_RND, 0.1f, 1.3f, -0.22f, 0, 0, 1, 0.1f, 1330 } } },
    { "slaughter mode:quick_kill_5", "Slaughter 5: grab right, toss left (knives in the chest)", { { TX_HIT, -0.02f, 1.39f, 0.16f, 0, 0, -1, 0.05f, 200 }, { TX_RND, -0.02f, 1.39f, 0.21f, 0, 0, -1, 0.08f, 200 }, { TX_HIT, -0.12f, 1.29f, 0.11f, 0, 0, -1, 0.05f, 300 }, { TX_RND, -0.12f, 1.29f, 0.17f, 0, 0, -1, 0.08f, 300 } } },
    { "slaughter mode:quick_kill_6", "Slaughter 6: grab left, toss right (knives in the chest)", { { TX_HIT, -0.03f, 1.4f, 0.16f, 0, 0, -1, 0.05f, 100 }, { TX_RND, -0.03f, 1.4f, 0.21f, 0, 0, -1, 0.08f, 100 }, { TX_HIT, 0.07f, 1.4f, 0.15f, 0, 0, -1, 0.05f, 230 }, { TX_RND, 0.07f, 1.4f, 0.2f, 0, 0, -1, 0.08f, 230 } } },
    { "slaughter mode:quick_kill_7", "Slaughter 7: arm flip + kick (back hits the ground, kick in the lower back)", { { TX_RND, -0.09f, 1, -0.22f, 0, 0, 1, 0.1f, 1100 }, { TX_RND, -0.14f, 1.41f, -0.22f, 0, 0, 1, 0.09f, 1170 }, { TX_DENSE, -0.09f, 1.15f, -0.22f, 0, 0, 1, 0.08f, 1670 } } },
    { "slaughter mode:quick_kill_9", "Slaughter 9: diving tackle (knives at chest + shoulder, back slammed)", { { TX_HIT, 0.07f, 1.5f, 0.14f, 0, 0, -1, 0.05f, 230 }, { TX_RND, 0.07f, 1.5f, 0.19f, 0, 0, -1, 0.07f, 230 }, { TX_RND, -0.1f, 1.66f, 0.01f, 0, -1, 0, 0.07f, 230 }, { TX_RND, 0.05f, 1.45f, -0.22f, 0, 0, 1, 0.11f, 400 } } },
    { "slaughter mode:quick_kill_10", "Slaughter 10: lift + throw forward (knife in the chest, then the groin)", { { TX_HIT, -0.05f, 1.32f, 0.17f, 0, 0, -1, 0.05f, 370 }, { TX_RND, -0.05f, 1.32f, 0.22f, 0, 0, -1, 0.09f, 370 }, { TX_HIT, -0.1f, 0.85f, 0.14f, 0, 0, -1, 0.05f, 970 }, { TX_DENSE, -0.1f, 0.85f, 0.2f, 0, 0, -1, 0.09f, 970 }, { TX_DRIP, -0.1f, 0.78f, 0.18f, 0, 0, -1, 0.09f, 1300 } } },
    { "slaughter mode:quick_kill_11", "Slaughter 11: lift by shoulder + slam (knife in the shoulder + chest, back slammed)", { { TX_HIT, -0.12f, 1.66f, -0.01f, 0, -1, 0, 0.05f, 170 }, { TX_RND, -0.12f, 1.68f, -0.01f, 0, -1, 0, 0.09f, 170 }, { TX_HIT, 0.02f, 1.43f, 0.16f, 0, 0, -1, 0.05f, 400 }, { TX_RND, 0.02f, 1.43f, 0.21f, 0, 0, -1, 0.08f, 400 }, { TX_RND, 0.12f, 1.43f, -0.22f, 0, 0, 1, 0.1f, 1900 } } },
    { "slaughter mode:quick_kill_12", "Slaughter 12: lift + throw over the head (knife in the stomach)", { { TX_HIT, -0.03f, 1.16f, 0.18f, 0, 0, -1, 0.05f, 270 }, { TX_RND, -0.03f, 1.16f, 0.24f, 0, 0, -1, 0.1f, 270 } } },
    { "slaughter mode:quick_kill_13", "Slaughter 13: lift + slam (knives in chest + groin, back slammed)", { { TX_HIT, -0.11f, 1.42f, 0.14f, 0, 0, -1, 0.05f, 230 }, { TX_RND, -0.11f, 1.42f, 0.19f, 0, 0, -1, 0.08f, 230 }, { TX_HIT, -0.05f, 0.86f, 0.15f, 0, 0, -1, 0.05f, 500 }, { TX_DENSE, -0.05f, 0.86f, 0.2f, 0, 0, -1, 0.09f, 500 }, { TX_DRIP, -0.05f, 0.79f, 0.18f, 0, 0, -1, 0.09f, 800 }, { TX_RND, -0.09f, 1.4f, -0.22f, 0, 0, 1, 0.1f, 1700 } } },
    { "slaughter mode:quick_kill_14", "Slaughter 14: stab to the stomach, then the spine", { { TX_HIT, 0.03f, 1.25f, 0.18f, 0, 0, -1, 0.05f, 1030 }, { TX_DENSE, 0.03f, 1.25f, 0.26f, 0, 0, -1, 0.12f, 1030 }, { TX_DRIP, 0.03f, 1.15f, 0.24f, 0, 0, -1, 0.11f, 1800 }, { TX_HIT, 0.02f, 1.4f, -0.18f, 0, 0, 1, 0.05f, 2600 }, { TX_DENSE, 0.02f, 1.4f, -0.26f, 0, 0, 1, 0.12f, 2600 }, { TX_DRIP, 0.02f, 1.3f, -0.24f, 0, 0, 1, 0.11f, 3000 } } },
    { "slaughter mode:quick_kill_15", "Slaughter 15: double stab to both ears", { { TX_HIT, 0.12f, 1.6f, -0.03f, -1, 0, 0, 0.05f, 570 }, { TX_RND, 0.14f, 1.6f, -0.03f, -1, 0, 0, 0.09f, 570 }, { TX_HIT, -0.12f, 1.58f, -0.02f, 1, 0, 0, 0.05f, 630 }, { TX_RND, -0.14f, 1.58f, -0.02f, 1, 0, 0, 0.09f, 630 }, { TX_DRIP, 0.14f, 1.52f, -0.03f, -1, 0, 0, 0.07f, 900 }, { TX_DRIP, -0.14f, 1.5f, -0.02f, 1, 0, 0, 0.07f, 900 }, { TX_RND, -0.07f, 1.61f, -0.18f, 0, 0, 1, 0.08f, 1570 } } },
    { "slaughter mode:quick_kill_16", "Slaughter 16: toss two knives, stab with them (neck + chin)", { { TX_HIT, 0.04f, 1.52f, 0.10f, 0, 0, -1, 0.05f, 1700 }, { TX_DENSE, 0.04f, 1.52f, 0.12f, 0, 0, -1, 0.07f, 1700 }, { TX_HIT, -0.03f, 1.56f, 0.13f, 0, 0, -1, 0.05f, 1700 }, { TX_RND, -0.03f, 1.56f, 0.15f, 0, 0, -1, 0.07f, 1700 }, { TX_DRIP, 0, 1.46f, 0.13f, 0, 0, -1, 0.10f, 2100 } } },
    { "pistol:quick_kill_10", "pistol lift + shoot (upper left chest -> back of the neck)", {
        { TX_HIT, -0.09f, 1.42f, 0.16f, 0, 0, -1, 0.05f, 767 }, { TX_DENSE, -0.09f, 1.42f, 0.24f, 0, 0, -1, 0.12f, 767 },
        { TX_DRIP, -0.09f, 1.33f, 0.22f, 0, 0, -1, 0.11f, 1000 }, { TX_STREAK, 0, 1.51f, -0.22f, 0, 0, 1, 0.12f, 780 } } },
    { "rifle:quick_kill_12", "rifle shoulder knockdown 2 (belly -> back, collar -> back of the head)", {
        { TX_HIT, 0.04f, 1.13f, 0.17f, 0, 0, -1, 0.05f, 1530 }, { TX_DENSE, 0.04f, 1.13f, 0.26f, 0, 0, -1, 0.13f, 1530 },
        { TX_RND, 0.04f, 1.37f, -0.26f, 0, 0, 1, 0.12f, 1540 }, { TX_HIT, 0.06f, 1.44f, 0.15f, 0, 0, -1, 0.05f, 1700 },
        { TX_RND, 0.06f, 1.44f, 0.20f, 0, 0, -1, 0.08f, 1700 }, { TX_RND, 0, 1.84f, -0.08f, 0, -1, 0, 0.09f, 1710 } } },
    { "missile:quick_kill_1", "launcher double bash (right back of the head, then top left)", {
        { TX_DENSE, 0.15f, 1.67f, -0.10f, -0.7071f, 0, 0.7071f, 0.10f, 433 }, { TX_DRIP, 0.14f, 1.58f, -0.10f, -0.7071f, 0, 0.7071f, 0.08f, 700 },
        { TX_RND, -0.05f, 1.86f, 0.02f, 0, -1, 0, 0.10f, 2300 }, { TX_SPLASH, -0.06f, 1.84f, 0.03f, 0, -1, 0, 0.08f, 2300 } } },
    { "default:quick_kill_3", "grab and throw down (top of head)", {
        { TX_RND, 0, 1.88f, 0, 0, -1, 0, 0.12f, 1400 }, { TX_SPLASH, 0.02f, 1.90f, 0.02f, 0, -1, 0, 0.09f, 1400 } } },
    { "default:quick_kill_4", "grab and throw down 2 (top of head)", {
        { TX_RND, 0, 1.88f, 0, 0, -1, 0, 0.12f, 1400 }, { TX_SPLASH, 0.02f, 1.90f, 0.02f, 0, -1, 0, 0.09f, 1400 } } },
};
struct PendingMarks { bool active, useTimer; const KillMarks* k; DWORD handle, mesh, tick; int maxMs; char anim[64]; };
static PendingMarks g_pend = {};
// v0.47: marks with a delay (multi-hit kills) wait in a small queue, painted on the victim found by its handle
struct SchedMark { DWORD due, handle; WMark m; float jx, jy; const char* name; };
// v1.118 (user, Nov 29: in photo mode the blood shows before the hit): timed marks run on the GAME clock [0x676BCC]
// (game ms; it stops in a pause / photo true freeze and follows slow motion and frame drops) instead of the PC clock.
static DWORD MarkClock() { __try { return *(volatile DWORD*)0x676BCC; } __except (1) { return GetTickCount(); } }
static SchedMark g_sched[48]; static int g_schedN = 0;
static DWORD VictimMesh(DWORD handle)
{
    DWORD mesh = 0;
    __try {
        DWORD obj = handle ? ((DWORD (__cdecl*)(DWORD))0x4A8D20)(handle) : 0;
        if (obj) mesh = *(volatile DWORD*)(obj + 0x94);
        if (!mesh) {
            DWORD p = *(volatile DWORD*)0x6B70FC;
            DWORD c = p ? ((DWORD (__cdecl*)(DWORD))0x4A8D20)(*(volatile DWORD*)(p + 0x87C)) : 0;
            if (c) mesh = *(volatile DWORD*)(c + 0x94);
        }
    } __except (1) { mesh = 0; }
    return mesh;
}
static int PaintMark(DWORD mesh, const WMark& m, float jx, float jy)
{
    return PaintLocal(SpatTex(m.tex), mesh, m.x + (m.dx == 0 ? jx : 0), m.y + (m.dy == 0 ? jy : 0), m.z + (m.dz == 0 ? jx : 0),
                      m.dx, m.dy, m.dz, m.size, 1);
}
static void RunSchedule()
{
    DWORD now = MarkClock();
    for (int i = 0; i < g_schedN; ) {
        SchedMark& e = g_sched[i];
        if ((int)(e.due - now) > 60000) { g_sched[i] = g_sched[--g_schedN]; continue; }   // clock reset (level load)
        if ((int)(now - e.due) < 0) { ++i; continue; }
        DWORD mesh = VictimMesh(e.handle);
        int ok = (mesh && DecalRoom(0.9f, 8)) ? PaintMark(mesh, e.m, e.jx, e.jy) : 0;
        if (GoreLogOk()) Log("gore: '%s' timed mark at +%d ms -> %s", e.name, e.m.ms, ok ? "painted" : (mesh ? "missed the body" : "victim gone"));
        g_sched[i] = g_sched[--g_schedN];
    }
}
static void PaintKillMarks(DWORD mesh, DWORD handle, const KillMarks* k, const char* anim, DWORD waited)
{
    if (!DecalRoom(0.9f, 12)) { Log("gore: quick kill '%s' - decal memory low, marks skipped", anim); return; }
    float jx = g_goreVary ? Jit(0.015f) : 0, jy = g_goreVary ? Jit(0.015f) : 0;
    int n = 0, want = 0, later = 0; char miss[16] = ""; int mi = 0;
    DWORD now = GetTickCount();
    for (const WMark& m : k->m) {
        if (m.size <= 0) continue;
        if (m.ms > 0 && g_schedN < 48) { g_sched[g_schedN++] = { MarkClock() + (DWORD)m.ms, handle, m, jx, jy, k->name }; ++later; continue; }
        ++want;
        int before = n;
        n += PaintMark(mesh, m, jx, jy);
        if (n == before && mi < 14) { miss[mi++] = (char)('0' + want); miss[mi] = 0; }
    }
    if (GoreLogOk()) Log("gore: '%s' = %s: %d of %d wound marks after %u ms, %d more timed%s%s", anim, k->name, n, want, waited, later,
                         miss[0] ? ", missed mark #" : "", miss);
}
// called every frame (mouse poll) and right after the grab: paint once the game's blood-drop timer has run out
static void PropStartPoll();
static void HookFxTick();
static void LimitMonitorTick();
static void PhysPoolPush();
static void GibBloodTick();
static void GorePendingUpdate()
{
    PhysPoolPush();                                          // v1.75
    LimitMonitorTick();                                      // v1.65
    GibBloodTick();                                          // v1.66
    PropStartPoll();
    RunSchedule();
    HookFxTick();                                            // v0.84
    if (!g_pend.active) return;
    DWORD waited = GetTickCount() - g_pend.tick;
    bool go = !g_pend.useTimer || (int)waited >= g_pend.maxMs;
    if (!go) {
        __try {
            bool set = ((char (__fastcall*)(void*, void*))0x525CC0)((void*)0x7D3AF4, nullptr) != 0;
            bool done = set && ((char (__fastcall*)(void*, void*))0x525C00)((void*)0x7D3AF4, nullptr) != 0;
            go = done || !set;
        } __except (1) { go = true; }
    }
    if (!go) return;
    g_pend.active = false;
    // the victim may be a corpse by now: same mesh object if the entity still exists, else the QK corpse
    DWORD mesh = 0;
    __try {
        DWORD obj = ((DWORD (__cdecl*)(DWORD))0x4A8D20)(g_pend.handle);
        if (obj) mesh = *(volatile DWORD*)(obj + 0x94);
        if (!mesh) {
            DWORD p = *(volatile DWORD*)0x6B70FC;
            DWORD c = p ? ((DWORD (__cdecl*)(DWORD))0x4A8D20)(*(volatile DWORD*)(p + 0x87C)) : 0;
            if (c) mesh = *(volatile DWORD*)(c + 0x94);
        }
    } __except (1) { mesh = 0; }
    if (!mesh) { Log("gore: quick kill '%s' - victim gone before the blood, marks skipped", g_pend.anim); return; }
    PaintKillMarks(mesh, g_pend.handle, g_pend.k, g_pend.anim, waited);
}
// v0.47: PROP quick kills (bottle, cleaver, wrench, crowbar, nightstick, katana, TV) are env-kill groups. The running
// group = [0x7E2DBC]; its +EffectDeath id is at group +0x20 (parser 0x4D609C) -> identifies the kill. Hit times come
// from the animations (30 fps, frame * 33 ms after the group starts). Bat: the head gibs (clothes blood does it).
// Victim = the quick-kill victim at grab-finish. The group's own table
// mark (+0x44..+0x50, size at +0x50) is switched off (size 0) for these kills: the animation check showed it is off.
static const KillMarks kPropMarks[] = {
    { "qk_bottle", "bottle (face)", {
        { TX_DENSE, -0.02f, 1.61f, 0.15f, 0, 0, -1, 0.09f, 1230 }, { TX_SPLASH, 0, 1.62f, 0.16f, 0, 0, -1, 0.11f, 1230 },
        { TX_DRIP, -0.02f, 1.55f, 0.14f, 0, 0, -1, 0.08f, 1250 } } },
    { "qk_cleaver", "cleaver (top front right of the head)", {
        { TX_HIT, 0.07f, 1.82f, 0.05f, 0, -1, 0, 0.06f, 700 }, { TX_RND, 0.07f, 1.84f, 0.05f, 0, -1, 0, 0.09f, 700 },
        { TX_DENSE, 0.06f, 1.70f, 0.15f, 0, 0, -1, 0.08f, 720 }, { TX_DRIP, 0.05f, 1.62f, 0.14f, 0, 0, -1, 0.08f, 900 } } },
    { "qk_wrench", "wrench (stomach hit, then impaled in the back)", {
        { TX_HIT, 0, 1.11f, 0.17f, 0, 0, -1, 0.05f, 770 }, { TX_DENSE, 0, 1.11f, 0.26f, 0, 0, -1, 0.14f, 770 },
        { TX_HIT, 0.02f, 1.30f, -0.17f, 0, 0, 1, 0.05f, 2130 }, { TX_DENSE, 0.02f, 1.30f, -0.26f, 0, 0, 1, 0.13f, 2130 },
        { TX_SPLASH, 0.02f, 1.32f, -0.28f, 0, 0, 1, 0.12f, 2150 }, { TX_DRIP, 0.02f, 1.20f, -0.25f, 0, 0, 1, 0.12f, 2600 } } },
    { "qk_crowbar", "crowbar (stabbed into the upper right side of the head)", {
        { TX_HIT, 0.12f, 1.68f, 0.02f, -1, 0, 0, 0.05f, 670 }, { TX_DENSE, 0.14f, 1.68f, 0.02f, -1, 0, 0, 0.08f, 670 },
        { TX_SPLASH, 0.14f, 1.70f, 0.01f, -1, 0, 0, 0.09f, 690 }, { TX_DRIP, 0.14f, 1.60f, 0.02f, -1, 0, 0, 0.08f, 900 } } },
    { "qk_tonfa", "nightstick (left neck, left shoulder, back of neck, left head)", {
        { TX_DENSE, -0.12f, 1.50f, 0.03f, 1, 0, 0, 0.08f, 470 }, { TX_RND, -0.18f, 1.52f, 0, 0, -1, 0, 0.09f, 1000 },
        { TX_DENSE, 0, 1.50f, -0.16f, 0, 0, 1, 0.09f, 2170 }, { TX_SPLASH, -0.14f, 1.62f, 0, 1, 0, 0, 0.08f, 4170 } } },
    { "qk_katana", "katana (thrust through the chest, out the back)", {
        { TX_HIT, -0.02f, 1.24f, 0.17f, 0, 0, -1, 0.05f, 430 }, { TX_DENSE, -0.02f, 1.24f, 0.27f, 0, 0, -1, 0.15f, 430 },
        { TX_STREAK, -0.02f, 1.24f, -0.28f, 0, 0, 1, 0.16f, 450 }, { TX_DRIP, -0.02f, 1.14f, 0.25f, 0, 0, -1, 0.12f, 600 } } },
    { "qk_tv", "TV (chest + back)", {
        { TX_DENSE, 0, 1.30f, 0.30f, 0, 0, -1, 0.22f, 1270 }, { TX_SPLASH, 0, 1.33f, 0.30f, 0, 0, -1, 0.18f, 1270 },
        { TX_RND, 0, 1.35f, -0.30f, 0, 0, 1, 0.22f, 1270 }, { TX_DENSE, 0, 1.28f, -0.30f, 0, 0, 1, 0.18f, 1300 } } },
};
// "group:quick_kill_N" of the active quick-kill record [0x7D1130] (+0 group index -> 0x61F040, +0x54 tag -> 0x61EB08)
static void QkKeyNow(char* anim, size_t n, DWORD* recOut)
{
    anim[0] = 0; if (recOut) *recOut = 0;
    __try {
        DWORD rec = *(volatile DWORD*)0x7D1130;
        if (recOut) *recOut = rec;
        if (rec) {
            int g = *(volatile int*)rec, t = *(volatile int*)(rec + 0x54);
            const char* gs = (g >= 0 && g < 0x20) ? *(const char**)(0x61F040 + g * 4) : nullptr;
            const char* ts = (t >= 0x101 && t < 0x119) ? *(const char**)(0x61EB08 + t * 4) : nullptr;
            if (gs && ts) _snprintf(anim, n - 1, "%s:%s", gs, ts);
            for (char* c = anim; *c; ++c) *c = (char)tolower((unsigned char)*c);
        }
    } __except (1) { anim[0] = 0; }
}
static const KillMarks* KillMarksOf(const char* key)
{
    for (const auto& km : kKillMarks) if (key[0] && !strcmp(key, km.anim)) return &km;
    return nullptr;
}
static int g_propIds[8]; static bool g_propIdsDone = false;
static DWORD g_propLastG = 0, g_propLastV = 0, g_propDoneV = 0;
static const KillMarks* PropKillOf(DWORD g, int* idOut)
{
    const int nProps = (int)(sizeof(kPropMarks) / sizeof(kPropMarks[0]));
    if (!g_propIdsDone) {
        g_propIdsDone = true;
        for (int i = 0; i < nProps; ++i) {
            __try { g_propIds[i] = ((int (__cdecl*)(const char*))0x40E440)(kPropMarks[i].anim); } __except (1) { g_propIds[i] = -1; }
        }
    }
    int id = -1; __try { id = *(volatile int*)(g + 0x20); } __except (1) { return nullptr; }
    if (idOut) *idOut = id;
    for (int i = 0; i < nProps; ++i) if (id >= 0 && g_propIds[i] == id) return &kPropMarks[i];
    return nullptr;
}
static void PropSchedule(DWORD g, const KillMarks* k, int id, DWORD handle, const char* when)
{
    __try { *(volatile float*)(g + 0x50) = 0.0f; } __except (1) {}   // the table's own (misplaced) mark off
    Log("gore: prop kill %s (effect id %d), victim handle %08X - marks timed from %s", k->name, id, handle, when);
    float jx = g_goreVary ? Jit(0.015f) : 0, jy = g_goreVary ? Jit(0.015f) : 0;
    DWORD now = GetTickCount();
    for (const WMark& m : k->m)
        if (m.size > 0 && g_schedN < 48) g_sched[g_schedN++] = { MarkClock() + (DWORD)m.ms, handle, m, jx, jy, k->name };
    g_propDoneV = handle;
}
// v0.84 (test): MEAT HOOK IMPALE blood. The Meat1 hook spots reuse the zoo's tiki kill (group "Zoo Tiki Impale",
// death effect env_kill_tiki), so the hook kill = that effect id while the Punisher stands at the Meat1 hook wall
// (box below - test only; the zoo's tiki torches are elsewhere). Times are ms from the kill's start: the victim is
// lifted onto the hook at about frame 80 of male_ek_tikikill.rfa (30 fps) = 2.7 s.
//   marks: exit wound on the chest + entry on the upper back (bind height 1.34 = 10 cm above male-spine1, where the
//          2.0 m hook meets the lifted body), blood running down front and back, blood on the chin
//   spurts: blood_hit_0 on the neck point (follows the body) = the wound; blood_hit_2 at the mouth (head bone + offset)
//   drops: the game's own quick-kill blood drops 0x41F5C0(handle, blood point, pos, count, ms between, 0.95, -1)
//          (as 0x4CB5F1 calls it for knife kills: point = [0x6B7108 + skel * 0x2D0 + 0xD4]) -> drops on the floor
// v0.84.2: times from the death effect env_kill_tiki = the moment he is stabbed (v0.84.1 Deck test: everything came
// ~2.7 s late); more on the upper chest (user); splash moved in (x 0.02 / z 0.28 missed the body every time)
static const KillMarks kHookMarks = { "env_kill_tiki", "meat hook (upper chest, in the back, out the front)", {
    { TX_HIT, 0, 1.34f, 0.17f, 0, 0, -1, 0.05f, 0 }, { TX_DENSE, 0, 1.34f, 0.27f, 0, 0, -1, 0.15f, 0 },
    { TX_SPLASH, 0, 1.37f, 0.27f, 0, 0, -1, 0.13f, 60 }, { TX_DENSE, -0.03f, 1.46f, 0.26f, 0, 0, -1, 0.13f, 120 },
    { TX_SPLASH, 0.04f, 1.49f, 0.25f, 0, 0, -1, 0.11f, 200 }, { TX_DRIP, 0, 1.22f, 0.25f, 0, 0, -1, 0.14f, 600 },
    { TX_DRIP, 0.03f, 1.12f, 0.25f, 0, 0, -1, 0.12f, 1500 },
    { TX_HIT, 0, 1.34f, -0.17f, 0, 0, 1, 0.05f, 0 }, { TX_DENSE, 0, 1.34f, -0.27f, 0, 0, 1, 0.16f, 0 },
    { TX_STREAK, 0, 1.30f, -0.28f, 0, 0, 1, 0.15f, 100 }, { TX_DRIP, 0, 1.20f, -0.25f, 0, 0, 1, 0.13f, 900 },
    { TX_DRIP, 0, 1.55f, 0.14f, 0, 0, -1, 0.07f, 500 } } };
struct HookFx { DWORD due; DWORD handle; int kind; int n; float floorY; int tiki; };   // v1.43: + the floor height at the stab, v1.44: + tiki kill   // kind 0 = wound spurt, 1 = mouth spurt, 2 = floor drops, 3 = bear-trap pool,
                                                                 // 4 = qk_gullet spray, 5/6 = game drops, 7 = l_blood_drip01 drip (v0.84.10)
static HookFx g_hookFx[64]; static int g_hookFxN = 0;
// v1.43 (Deck, tiki kill: pools floating 0.5 m up): the pool and the drip splashes used the Punisher's feet height at
// the moment they spawned - the pool is re-spawned every 20 s, so after he stepped onto the tiki bar's raised floor
// they hung in the air. Now every effect keeps the floor height taken at the stab.
static float g_hookFloorNow = -1000.0f;   // set by HookFire for the pushes it makes
static int g_hookKind = 0;   // v1.41: 0 = meat hook (Meat1), 1 = tiki torch (zoo1)
static int g_spikeSplat = 0; // v1.45: tiki spike blood splat - off until the world decal shows (see kind 8)
static void HookPush(DWORD due, DWORD h, int kind, int n, float fy = -1000.0f, int tiki = -1)
{
    if (fy < -999.0f) fy = g_hookFloorNow;
    if (tiki < 0) tiki = g_hookKind;
    if (g_hookFxN < 64) g_hookFx[g_hookFxN++] = { due, h, kind, n, fy, tiki };
}
static int g_hookTikiId = -2, g_hookWoundId = -2, g_hookMouthId = -2, g_hookPoolId = -2, g_hookSprayId = -2, g_hookDripId = -2, g_hookSplashId = -2;
static DWORD g_hookLastV = 0;
extern DWORD g_hookOldCorpse;
static DWORD g_hookFixH = 0, g_hookFixFrom = 0, g_hookFixUntil = 0; static int g_hookFixLog = 0;   // v0.84.7: depth fix
static void g_apStabSet();   // v1.37 diag (defined with HookApproachTick)
// v1.41 (user: "apply the blood and gore from the hook kill to the tiki kill"): the zoo1 tiki torch impale = the same
// kill (death effect env_kill_tiki), so outside the Meat1 hook area it gets the same added blood. Its position / depth
// are left alone (the depth measuring is for the hooks only). The drip and the floor pool need 3 effect files + the
// pool texture that only Meat1 has - the zoo1 part (recipe zoo1_tiki_blood.py) adds them to zoo1.vpp; without them the
// tiki kill gets the marks, the spray and the spurts only (an effect whose file the level lacks is not spawned).
// g_hookKind (declared above HookPush): 0 = meat hook (Meat1), 1 = tiki torch (zoo1)
static int g_tikiFiles = -1; // zoo1.vpp has the drip / pool files: -1 not checked yet, 0 no, 1 yes
static bool TikiFilesThere()
{
    if (g_tikiFiles >= 0) return g_tikiFiles == 1;
    g_tikiFiles = 0;
    char exe[MAX_PATH], q[MAX_PATH]; GetModuleFileNameA(NULL, exe, MAX_PATH); if (char* z = strrchr(exe, '\\')) *z = 0;
    snprintf(q, MAX_PATH, "%s\\dvd_pc\\data\\shipping\\zoo\\zoo1.vpp", exe);
    if (FILE* f = fopen(q, "rb")) {                     // the packfile's name directory is near the start
        static char buf[262144]; size_t n = fread(buf, 1, sizeof(buf), f); fclose(f);
        bool a = false, b = false;
        for (size_t i = 0; i + 22 <= n; ++i) {
            if (!a && !_strnicmp(buf + i, "env_kill_bear_trp.rxe", 21)) a = true;
            if (!b && !_strnicmp(buf + i, "blood_drip01.rxe", 16)) b = true;
            if (a && b) break;
        }
        g_tikiFiles = (a && b) ? 1 : 0;
    }
    Log("tiki kill: zoo1.vpp %s the drip / pool files", g_tikiFiles ? "has" : "does NOT have (marks + spray only)");
    return g_tikiFiles == 1;
}
static bool HookArea()
{
    DWORD p = *(volatile DWORD*)0x6B70FC; if (!p) return false;
    float x = *(volatile float*)(p + 0x1C), y = *(volatile float*)(p + 0x20), z = *(volatile float*)(p + 0x24);
    // v0.84.6: all 23 Meat1 wall hooks (Meat1.dbr racks, out\next_build\hooks_meat1.json): the x -68 wall (z -10..53)
    // and the back-to-back racks around z 7..12 (x -89..-82)
    if (y < -1.0f || y > 2.0f) return false;
    return (x > -72.0f && x < -66.0f && z > -12.0f && z < 55.0f) || (x > -91.0f && x < -79.0f && z > 4.0f && z < 15.0f);
}
static void HookIds()
{
    if (g_hookTikiId == -2) {
        __try {
            g_hookTikiId  = ((int (__cdecl*)(const char*))0x40E440)("env_kill_tiki");
            g_hookWoundId = ((int (__cdecl*)(const char*))0x40E440)("blood_hit_0");
            g_hookMouthId = ((int (__cdecl*)(const char*))0x40E440)("blood_hit_2");
            g_hookPoolId  = ((int (__cdecl*)(const char*))0x40E440)("env_kill_bear_trp");
            g_hookSprayId = ((int (__cdecl*)(const char*))0x40E440)("qk_gullet");     // v0.84.8: pistol lift-and-shoot spray
            g_hookDripId  = ((int (__cdecl*)(const char*))0x40E440)("l_blood_drip01"); // v0.84.10: Meat1's own falling drip
            g_hookSplashId = ((int (__cdecl*)(const char*))0x40E440)("l_blood_hit01"); //   + its splash on the floor
        } __except (1) { g_hookTikiId = -1; }
        Log("hook kill: effect ids tiki %d, wound blood_hit_0 %d, mouth blood_hit_2 %d, bear-trap drip / pool %d", g_hookTikiId,
            g_hookWoundId, g_hookMouthId, g_hookPoolId);
    }
}
// v0.84.3: the death effect env_kill_tiki is spawned when the kill STARTS (still in the human shield - Deck log:
// spawn, then "hostage released (animation set 12)"), not at the stab. So the start only arms a watch: the blood fires
// when the victim's head (mouth point) is lifted to hook height (> 2.05 m above the Punisher's feet) = the stab.
static DWORD g_hookWatchV = 0, g_hookWatchUntil = 0; static float g_hookWatchMax = 0;
DWORD g_hookOldCorpse = 0;             // v0.84.4: +0x87C when the kill started (the previous victim)
static void HookFire(DWORD g, DWORD v, const char* how);
static char g_hookVictimName[40] = "?";   // v1.27: the thug's model name, read from the LIVING thug at the start
static void HookBegin(DWORD g, DWORD v, const char* how)
{
    if (!v || v == g_hookLastV) return;
    g_hookLastV = v;
    g_hookWatchV = v; g_hookWatchUntil = GetTickCount() + 10000; g_hookWatchMax = -99.0f;
    Log("hook kill: victim %08X - waiting for the stab (%s)", v, how);
    __try {                                                      // v1.24 diag: where the kill starts
        DWORD pl = *(volatile DWORD*)0x6B70FC; DWORD ve = ((DWORD (__cdecl*)(DWORD))0x4A8D20)(v);
        strcpy(g_hookVictimName, "?");
        if (ve) {
            const char* q = *(const char* volatile*)(ve + 0x260); int i = 0;
            if ((DWORD)q > 0x10000) for (; i < 39 && q[i] >= 32 && q[i] < 127; ++i) g_hookVictimName[i] = q[i];
            g_hookVictimName[i ? i : 1] = 0; if (!i) g_hookVictimName[0] = '?';
        }
        if (pl && ve) {                                          // v1.35: + facing (degrees, atan2 of the forward row)
            volatile float* R = (volatile float*)(pl + 0x28); volatile float* V = (volatile float*)(ve + 0x28);
            Log("hook kill: start - Punisher at %.2f %.2f facing %.1f deg, thug at %.2f %.2f facing %.1f deg",
                *(volatile float*)(pl + 0x1C), *(volatile float*)(pl + 0x24), atan2f(R[6], R[8]) * 57.2958f,
                *(volatile float*)(ve + 0x1C), *(volatile float*)(ve + 0x24), atan2f(V[6], V[8]) * 57.2958f);
        }
    } __except (1) {}
}
static void HookFire(DWORD g, DWORD v, const char* how)
{
    // v0.86 (user: the toggle is for the ADDED blood, one switch for every environmental kill we change): the kill
    // always plays; [Gore] EnvKillBlood=0 (Original) = no marks, spray, drip or pool
    if (!g_envKillBlood) { Log("hook kill: victim %08X - environmental kill blood is Original, no added blood (%s)", v, how); return; }
    if (g) PropSchedule(g, &kHookMarks, g_hookTikiId, v, how);
    else {
        DWORD now0 = GetTickCount();
        for (const WMark& m : kHookMarks.m)
            if (m.size > 0 && g_schedN < 48) g_sched[g_schedN++] = { MarkClock() + (DWORD)m.ms, v, m, 0, 0, kHookMarks.name };
        g_propDoneV = v;
        Log("hook kill: marks timed from %s", how);
    }
    {   // v1.43: the floor = the Punisher's feet at the stab (he stands next to the hook / torch)
        DWORD pl = *(volatile DWORD*)0x6B70FC;
        g_hookFloorNow = pl ? *(volatile float*)(pl + 0x20) : -1000.0f;
    }
    DWORD now = GetTickCount();                                // v0.84.10: earlier kills keep their drip / pool refresh
    // v0.84.8 (user, test 8 video: the 10 small spurts "fire off multiple times but don't look good"): ONE spray,
    // the pistol lift-and-shoot quick kill's qk_gullet, attached to the thug the way the game attaches a QK spray
    HookPush(now, v, 4, 0);
    // v0.84.9 (test 9: the bear trap effect's drips started at the LEG + a mist burst at the crotch; Meat1's copy is now
    // pool-only): the drip = the game's own blood drops from a world point at the chest wound, two runs
    // v0.84.10 (test 10: the game drops are only floor splats - nothing falls): the drip = Meat1's own l_blood_drip01
    // (the drip of the hanging meat, with its drip sound) from the chest wound, repeated; the pool is refreshed
    // v1.45: blood splats on the tiki spike (kind 8) - OFF: the decal record is made (laptop SplatTest: list 0 -> 1,
    // ray hits, gates pass) but nothing shows on screen yet. Research note in RESUME (Nov 21).
    if (g_hookKind == 1 && g_spikeSplat) { HookPush(now + 500, v, 8, 0); HookPush(now + 850, v, 8, 1); }
    if (g_hookKind == 0 || TikiFilesThere()) {   // v1.41: the tiki kill only with the zoo1 part installed
        HookPush(now + 200, v, 7, 0);
        HookPush(now + 450, v, 3, 0);              // v0.84.2: bear-trap pool (Meat1's copy is pool-only since v0.84.9)
    }
    // v0.84.9: depth fix OFF - test 9 log: writing the thug's position does not stick (the game sets it again every
    // frame; the logged depth kept the same / grew while it "moved" him 10 cm per frame)
    // v1.24: the depth fix is armed at the stab (HookWatchTick) and waits until the body has SETTLED (see HookDepthTick)
    Log("%s: victim %08X - 10 marks, the qk_gullet spray%s scheduled (%s)", g_hookKind ? "tiki kill" : "hook kill", v,
        (g_hookKind == 0 || TikiFilesThere()) ? " + the drip / pool" : "", how);
}
static bool HookKillStart(DWORD g, DWORD v)
{
    int id = -1; __try { id = *(volatile int*)(g + 0x20); } __except (1) { return false; }
    HookIds();
    if (id < 0 || id != g_hookTikiId) return false;
    bool area = false; __try { area = HookArea(); } __except (1) {}
    g_hookKind = area ? 0 : 1;                  // v1.41: outside the Meat1 hooks = the zoo tiki torch
    HookBegin(g, v, area ? "the group (meat hook)" : "the group (tiki torch)");
    return true;
}
// v0.84.1: v0.84 never saw the hook kill start through the group poll (Deck log: no "hook kill" line - the kill starts
// from a human shield). The quick kill's death effect (env_kill_tiki) is spawned at the START of the kill (rumble
// note v0.19), so it is the trigger now; the victim = the shield / quick-kill handle at Punisher +0x87C / +0x878.
// v0.84.2: f = the spawn call's stack (f[1] id, f[6] parent handle = the entity the effect is attached to). v0.84.1
// took +0x878 when there was no shield - a stale handle of an earlier victim (orange thug: no marks on him).
static void __cdecl HookOnSpawn(const DWORD* f)
{
    int id = (int)f[1];
    if (id < 0) return;
    HookIds();
    if (id != g_hookTikiId) return;
    __try {
        DWORD p = *(volatile DWORD*)0x6B70FC; if (!p) return;
        DWORD ph = *(volatile DWORD*)(p + 0x14), a = *(volatile DWORD*)(p + 0x87C), b = *(volatile DWORD*)(p + 0x878);
        DWORD par = f[6];
        bool area = HookArea();
        Log("hook kill: env_kill_tiki spawned - in the hook area %d, parent %08X, +87C %08X, +878 %08X", (int)area, par, a, b);
        g_hookKind = area ? 0 : 1;              // v1.41: outside the Meat1 hooks = the zoo tiki torch (same blood)
        // v0.84.4 (user: the blood showed on the thug ALREADY on the hook when the NEXT kill started): +0x87C is the
        // corpse of the LAST quick-kill / shield victim (see the gore code), +0x878 the thug in the shield now.
        DWORD v = 0;
        if (b && b != 0xFFFFFFFF && b != ph && ((DWORD (__cdecl*)(DWORD))0x4A8D20)(b)) v = b;
        g_hookOldCorpse = a;
        if (!v) { Log("hook kill: no victim handle"); return; }
        HookBegin(0, v, area ? "the death effect (meat hook)" : "the death effect (tiki torch)");
    } __except (1) { Log("hook kill: start raised an exception"); }
}
// head bone -> mouth, in world space (bone matrices = model space, model -> world with the entity's +0x28 rows)
// v0.84.7: bone + offset in bone axes. Deck test 7: the face points along the bone's -Z (model -Z = facing), v0.84.5
// used +Z, so the mouth / wound spurts came out of the back of the head / into the rack. fwdOff now = toward the face.
static bool HookBone(DWORD ent, const char* bone, float upOff, float fwdOff, float* out);
static bool HookHeadPoint(DWORD ent, float upOff, float fwdOff, float* out) { return HookBone(ent, "male-head", upOff, fwdOff, out); }
static bool HookMouth(DWORD ent, float* out) { return HookHeadPoint(ent, 0.08f, 0.10f, out); }
bool g_boneRaw = false;   // v1.137: true = read the bone matrices as they are (no 0x529800 pose evaluation)
static bool HookBone(DWORD ent, const char* bone, float upOff, float fwdOff, float* out)
{
    DWORD mesh = *(volatile DWORD*)(ent + 0x94); if (!mesh) return false;
    if (!g_boneRaw) ((void (__cdecl*)(DWORD))0x529800)(mesh);
    DWORD skel = *(volatile DWORD*)(mesh + 0x474), mats = *(volatile DWORD*)(mesh + 8);
    if (!skel || !mats) return false;
    int n = *(volatile int*)(skel + 0x48) + *(volatile int*)(skel + 0x4C);
    DWORD recs = *(volatile DWORD*)(skel + 0x50);
    int hb = -1; size_t bl = strlen(bone) + 1;
    for (int i = 0; i < n && i < 80 && recs; ++i) if (!strncmp((const char*)(recs + 0x88 * i + 0x6C), bone, bl)) { hb = i; break; }
    if (hb < 0) return false;
    volatile float* m = (volatile float*)(mats + 0x30 * hb);
    float mp[3];
    for (int k = 0; k < 3; ++k) mp[k] = m[9 + k] + upOff * m[3 + k] - fwdOff * m[6 + k];
    volatile float* R = (volatile float*)(ent + 0x28);
    for (int k = 0; k < 3; ++k) out[k] = mp[0] * R[k] + mp[1] * R[3 + k] + mp[2] * R[6 + k] + *(volatile float*)(ent + 0x1C + 4 * k);
    static int logged = 0;
    if (logged++ < 3) {
        float hw[3];
        for (int k = 0; k < 3; ++k) hw[k] = m[9] * R[k] + m[10] * R[3 + k] + m[11] * R[6 + k] + *(volatile float*)(ent + 0x1C + 4 * k);
        Log("hook kill: head bone %d at %.2f %.2f %.2f, mouth %.2f %.2f %.2f (bone rows up %.2f %.2f %.2f fwd %.2f %.2f %.2f)",
            hb, hw[0], hw[1], hw[2], out[0], out[1], out[2], m[3], m[4], m[5], m[6], m[7], m[8]);
    }
    return true;
}
static bool HookMouth(DWORD ent, float* out);
// v1.131 NOOSE MOUTH BLOOD (user, Nov 29, Extended Cut only: "blood drip from his mouth after the body settles, kinda
// like the jail cell slam"). The noose victim = player +0x878 while the interrogation runs; once his track plays
// male_noose_die (killed, not let go) and he has hung still for a moment, free game blood drops fall from the mouth:
// a short run, then a slow drip for a minute (they land as floor splats under him). [Gore] EnvKillBlood (Extended).
extern int g_envKillBlood;
static float g_nooseDripDown = 0.05f;   // v1.137: [Developer] NooseDripDown (metres, negative = down)
static bool VictimPlays(DWORD ent, const char* part)
{
    DWORD mesh = *(volatile DWORD*)(ent + 0x94); if (!mesh) return false;
    int nt = *(volatile int*)(mesh + 0x10);
    for (int i = 0; i < nt && i < 6; ++i) {
        int idx = *(volatile int*)(mesh + 0x14 + i * 0x2C);
        if (idx >= 0 && idx < 0xC80 && strstr((const char*)(0xC9C988 + idx * 0x24), part)) return true;
    }
    return false;
}
static void NooseBloodTick(bool interrogating)
{
    // v1.132: the corpse list (0x6285A0, 0x668 each, vtable 0x5FF528) is searched for a new body playing male_noose_die.
    // v1.135 painted body marks - Deck: "looks like it's being stamped slowly, not natural" -> dropped.
    // v1.136 = the JAIL CELL DOOR'S OWN DRIP. Prison Cell Door: "+EffectPos2 neck / +EffectDeath2 env_kill_celld_head"
    // (an 8.3 s particle drip, prison2.vpp). Parser 0x4D5CB2 / 0x4D60A5: group record +0x0E = EffectPos2 (1 = head),
    // +0x24 = EffectDeath2 id. At the death (0x4C3EF0, 0x4C418F) the game spawns that id at the victim's head tag
    // (0x5298E0, the LIVE victim - right spot, unlike our corpse bone reads) or, for any other EffectPos2, at the hotspot.
    // The noose group has the slot empty: on Extended Cut it is filled with head + env_kill_celld_head; Original puts the
    // record's own values back. The effect file is added to prison3.vpp by the level part (recipe prison3_noose_drip.py);
    // a level without the file does not spawn it.
    static DWORD rec = 0, scanT = 0, seenH = 0; static BYTE origPos = 0; static int origId = -1, applied = -2; static float origOff[3] = {};
    (void)interrogating;
    DWORD now = GetTickCount();
    if (now - scanT < 500) return;
    scanT = now;
    __try {
        int cnt = *(volatile int*)0x7E2E14;
        DWORD g = 0;
        if (cnt > 0 && cnt <= 32) {
            int ord = ((int (__cdecl*)(const char*))0x4D1450)("Prison Noose");
            if (ord >= 0) for (int i = 0; i < cnt; ++i) { DWORD s2 = *(volatile DWORD*)(0x7E2DC0 + 4 * i); if (s2 && *(volatile int*)s2 == ord) { g = s2; break; } }
        }
        if (!g) { rec = 0; applied = -2; return; }
        if (g != rec) {                                   // freshly built from the table
            rec = g; applied = -2;
            origPos = *(volatile BYTE*)(g + 0x0E); origId = *(volatile int*)(g + 0x24);
            for (int k = 0; k < 3; ++k) origOff[k] = *(volatile float*)(g + 0x38 + 4 * k);
        }
        // v1.144 (user picked: drop the noose drip - it is placed once where the head is at death start, the body then
        // drops and swings, so it showed at the leg / back / beside him; retail has none): always the record's own values.
        int want = -1;
        if (want != applied) {
            // v1.137 (Deck 1.136: the drip floated ABOVE him): env_kill_celld_head is authored for the cell door's "neck"
            // spot = the hotspot at the Punisher's FEET height - the drip itself sits ~1.5 m up inside the effect. At the
            // head it came out ~1.5 m over the head. The group's effect offset (+0x38/+0x3C/+0x40, added after the
            // hotspot turn; the noose has no first death effect that would share it) is set to 1.53 m down: the
            // authored neck height + 8 cm from the head tag down to the mouth.
            // v1.141 (Deck 1.140 screen 20261201154124: the drip column started at the LOWER LEG): -1.53 was far too low;
            // 0 floated over the head (1.136) -> -0.15 (mouth just under the head tag).
            // v1.142 (Deck 1.141 screen 20261201160026: column starts at the upper back / shoulder) -> +0.05.
            if (want >= 0) { *(volatile BYTE*)(g + 0x0E) = 1; *(volatile int*)(g + 0x24) = want;
                             *(volatile float*)(g + 0x38) = 0; *(volatile float*)(g + 0x3C) = g_nooseDripDown; *(volatile float*)(g + 0x40) = 0; }
            else { *(volatile BYTE*)(g + 0x0E) = origPos; *(volatile int*)(g + 0x24) = origId;
                   for (int k = 0; k < 3; ++k) *(volatile float*)(g + 0x38 + 4 * k) = origOff[k]; }
            applied = want;
            if (want >= 0) Log("noose blood: Prison Noose 2nd death effect = env_kill_celld_head (id %d) at the head, %.2f m down (retail offset %.2f %.2f %.2f) - the jail cell drip", want, g_nooseDripDown, origOff[0], origOff[1], origOff[2]);
            else Log("noose blood: Prison Noose 2nd death effect = retail (%d) - no drip (v1.144)", origId);
        }
        for (int i = 0; i < 64; ++i) {                    // log only: the hanged body
            DWORD c = 0x6285A0 + i * 0x668;
            if (*(volatile DWORD*)c != 0x5FF528) continue;
            DWORD ch = *(volatile DWORD*)(c + 0x14);
            if (ch == seenH) continue;
            char an[32]; if (!CorpseAnimName(c, an, sizeof(an)) || !strstr(an, "male_noose_die")) continue;
            seenH = ch;
            Log("noose blood: corpse %08X hanged (drip %s)", c, applied >= 0 ? "on" : "off");
            break;
        }
    } __except (1) { rec = 0; }
}
// v1.138 NOOSE ANIM SPEED LOG (user, Nov 30: the hanging thug "struggles very fast, like fast forward"; the noose .rfa
// files are byte-identical in PC / Xbox / PS2 builds, so the speed comes from how they are played). While the Prison
// Noose runs: every 100 ms the victim's and the Punisher's animation tracks (mesh +0x14, 0x2C each: +0 anim index,
// +4..+0x28 raw fields - one of them is the play time) + the interrogation progress (player +0x1648, its velocity
// +0x164C), the stick the game reads (0x7E2E98 pretend stick) and the frame time 0x6769EC. Real ms since the start
// lets the play time be compared with the clock. [Developer] NooseAnimLog (1.138 test: on), 600 lines per noose.
static int g_nooseAnimLog = 0;
static void LogTracks(const char* who, DWORD ent)
{
    DWORD mesh = ent ? *(volatile DWORD*)(ent + 0x94) : 0; if (!mesh) return;
    int nt = *(volatile int*)(mesh + 0x10);
    for (int i = 0; i < nt && i < 5; ++i) {
        DWORD tr = mesh + 0x14 + i * 0x2C; int idx = *(volatile int*)tr;
        const char* an = (idx >= 0 && idx < 0xC80) ? (const char*)(0xC9C988 + idx * 0x24) : "?";
        // v1.140 (track layout from the mesh update 0x52E5ED / play 0x52C070): +4 start time, +8 TIME NOW (both int),
        // +0xC end (100000000 = none), +0x14 flags (4 = backwards), +0x18 SPEED (float, time += frame delta x speed),
        // +0x1C weight, +0x24 fade-out step
        volatile int* n = (volatile int*)tr; volatile float* f = (volatile float*)tr;
        Log("noose anim:   %s %d '%.22s' time %d (start %d) speed %.3f weight %.3f flags %X fade %.3f", who, i, an,
            n[2], n[1], f[6], f[7], n[5], f[9]);
    }
}
// v1.141 NOOSE STRUGGLE SPEED (user, Dec 1: 1.140 log = the struggle loops play at the normal rate, 4770 units/s, no
// restarts - male_noose_1..4 / pnsh_noose_1..4 are 6400-unit (1.33 s) loops, byte-identical in every build, so the fast look
// is authored). [Gameplay] NooseStruggleSpeed 0 = 100 % (retail), 1 = 75 %, 2 = 60 %, 3 = 50 %. Every frame while the
// Prison Noose runs, the thug's AND Frank's noose_1..4 tracks (they are a synced pair: same time) get only that share of
// the time the game advanced since our last write (track +8 = time; loops wrap at 6400). noose_start / noose_die untouched.
static int g_nooseSpeed = 1;   // v1.147: fixed 75 % on noose_4 (user approved 1.146; menu row + ini key removed)
// v1.142 (Deck 1.141: no change - log still 480 / 100 ms): looping tracks do NOT keep their own time. 0x52E0B0 advances ONE
// shared loop phase per mesh, mesh +0x29C (0..1, step = dt x 4800 / weighted loop length), then sets every looping
// track's time = start + (end - start) x (phase - track +0x20). So the phase is slowed: each frame the change since our
// last write is scaled by k (wrap at 1). Only while that mesh plays a noose_1..4 track.
// v1.143 (user, 1.142 at 75 %: "getting better - only slow down noose 4, that's the fastest"): the slowdown is weighted by
// noose_4's blend weight (track +0x1C) on the thug: noose_1..3 play at full speed, noose_4 at the chosen speed, the blend
// in between eases over. Frank uses the thug's weight, so the pair stays in step.
static float g_noose4w = 0.0f;
static bool NoosePlaysLoop(DWORD mesh)
{
    int nt = *(volatile int*)(mesh + 0x10);
    bool any = false; float w4 = 0.0f;
    for (int i = 0; i < nt && i < 8; ++i) {
        int idx = *(volatile int*)(mesh + 0x14 + i * 0x2C);
        if (idx < 0 || idx >= 0xC80) continue;
        const char* an = (const char*)(0xC9C988 + idx * 0x24);
        const char* u = strstr(an, "_noose_");
        if (u && u[7] >= '1' && u[7] <= '4' && u[8] == '.' && (!strncmp(an, "male_", 5) || !strncmp(an, "pnsh_", 5))) {
            any = true;
            if (u[7] == '4') { float w = *(volatile float*)(mesh + 0x14 + i * 0x2C + 0x1C); if (w > w4) w4 = w; }
        }
    }
    if (any) g_noose4w = w4 > 1.0f ? 1.0f : w4;
    return any;
}
static void NooseSlowTracks(DWORD ent, float* last, float k)
{
    DWORD mesh = ent ? *(volatile DWORD*)(ent + 0x94) : 0;
    if (!mesh || !NoosePlaysLoop(mesh)) { *last = -1.0f; return; }
    volatile float* ph = (volatile float*)(mesh + 0x29C);
    float p = *ph;
    if (!(p >= 0.0f && p <= 1.0f)) { *last = -1.0f; return; }
    if (*last >= 0.0f) {
        float d = p - *last; if (d < 0.0f) d += 1.0f;
        float ke = 1.0f - (1.0f - k) * g_noose4w;          // v1.143: only noose_4 is slowed
        if (d < 0.5f) { p = *last + d * ke; if (p >= 1.0f) p -= 1.0f; *ph = p; }
    }
    *last = p;
}
static void NooseSpeedTick(bool interrogating)
{
    static float thLast = -1.0f, frLast = -1.0f; static bool on = false;
    static const float kShare[4] = { 1.0f, 0.75f, 0.60f, 0.50f };
    int sel = (g_nooseSpeed < 0 || g_nooseSpeed > 3) ? 0 : g_nooseSpeed;
    bool noose = false;
    __try {
        DWORD cur = (interrogating && sel) ? *(volatile DWORD*)kCurrentInterrogation : 0;
        if (cur) { int ord = ((int (__cdecl*)(const char*))0x4D1450)("Prison Noose"); noose = ord >= 0 && *(volatile int*)cur == ord; }
        if (!noose) { on = false; return; }
        if (!on) { on = true; thLast = frLast = -1.0f;
                   Log("noose speed: struggle loops at %d %%", (int)(kShare[sel] * 100 + 0.5f)); }
        DWORD pl = *(volatile DWORD*)0x6B70FC; if (!pl) return;
        DWORD vh = *(volatile DWORD*)(pl + 0x878);
        DWORD ve = (vh && vh != 0xFFFFFFFF) ? ((DWORD (__cdecl*)(DWORD))0x4A9460)(vh) : 0;
        NooseSlowTracks(ve, &thLast, kShare[sel]);
        NooseSlowTracks(pl, &frLast, kShare[sel]);
    } __except (1) { on = false; }
}
static void NooseAnimTick(bool interrogating)
{
    static DWORD t0 = 0, last = 0; static int lines = 0; static bool on = false;
    NooseSpeedTick(interrogating);                       // v1.141
    if (!g_nooseAnimLog) return;
    __try {
        bool noose = false;
        DWORD cur = interrogating ? *(volatile DWORD*)kCurrentInterrogation : 0;
        if (cur) {
            int ord = ((int (__cdecl*)(const char*))0x4D1450)("Prison Noose");
            noose = ord >= 0 && *(volatile int*)cur == ord;
        }
        if (!noose) { if (on) Log("noose anim: interrogation over (%d ms)", (int)(GetTickCount() - t0)); on = false; return; }
        DWORD now = GetTickCount();
        if (!on) { on = true; t0 = now; last = 0; lines = 0;
                   Log("noose anim: START - columns = track fields +4..+0x28 as floats (one is the play time); progress / velocity / stick / frame dt per line"); }
        if (now - last < 100 || lines > 600) return;
        last = now;
        DWORD pl = *(volatile DWORD*)0x6B70FC; if (!pl) return;
        DWORD vh = *(volatile DWORD*)(pl + 0x878);
        DWORD ve = (vh && vh != 0xFFFFFFFF) ? ((DWORD (__cdecl*)(DWORD))0x4A9460)(vh) : 0;
        Log("noose anim: +%d ms  progress %.3f  velocity %.3f  stick %.2f  stage %d  fade %.2f  frame dt %.4f", (int)(now - t0),
            *(volatile float*)(pl + 0x1648), *(volatile float*)(pl + 0x164C), *(volatile float*)0x7E2E98,
            *(volatile int*)0x7D3B7C, *(volatile float*)0x7D3B6C, *(volatile float*)0x6769EC);   // v1.140: + stage / fade
        { DWORD tm = ve ? *(volatile DWORD*)(ve + 0x94) : 0, fm = *(volatile DWORD*)(pl + 0x94);   // v1.142: shared loop phase
          Log("noose anim:   loop phase thug %.3f  frank %.3f", tm ? *(volatile float*)(tm + 0x29C) : -1.0f, fm ? *(volatile float*)(fm + 0x29C) : -1.0f); }
        LogTracks("thug", ve);
        LogTracks("frank", pl);
        lines += 8;
    } __except (1) { on = false; }
}
static void HookWatchTick()
{
    if (!g_hookWatchV) return;
    DWORD now = GetTickCount();
    __try {
        DWORD ent = ((DWORD (__cdecl*)(DWORD))0x4A8D20)(g_hookWatchV);
        DWORD pl = *(volatile DWORD*)0x6B70FC;
        float m[3];
        DWORD c = pl ? *(volatile DWORD*)(pl + 0x87C) : 0;
        if (c && c != 0xFFFFFFFF && c != g_hookOldCorpse && ((DWORD (__cdecl*)(DWORD))0x4A8D20)(c)) {
            DWORD ce = ((DWORD (__cdecl*)(DWORD))0x4A8D20)(c);
            float up = -99.0f;
            if (HookMouth(ce, m)) up = m[1] - *(volatile float*)(pl + 0x20);
            g_hookWatchV = 0;
            g_apStabSet();   // v1.37
            Log("hook kill: stab - he is now the corpse %08X (head %.2f m up)", c, up);
            if (g_hookKind == 0) { g_hookFixH = c; g_hookFixFrom = now + 300; g_hookFixUntil = now + 20000; g_hookFixLog = 0; }   // v1.24 (v1.41: hooks only)
            HookFire(0, c, "the stab (new corpse)");
            return;
        }
        if (ent && pl && HookMouth(ent, m)) {
            float up = m[1] - *(volatile float*)(pl + 0x20);
            if (up > g_hookWatchMax) g_hookWatchMax = up;
            if (up > 2.05f) {
                DWORD v = g_hookWatchV; g_hookWatchV = 0;
                g_apStabSet();   // v1.37
                Log("hook kill: stab - head %.2f m up at %.2f %.2f %.2f (Punisher at %.2f %.2f facing %.1f deg)", up, m[0], m[1], m[2],
                    *(volatile float*)(pl + 0x1C), *(volatile float*)(pl + 0x24),
                    atan2f(((volatile float*)(pl + 0x28))[6], ((volatile float*)(pl + 0x28))[8]) * 57.2958f);   // v1.35
                if (g_hookKind == 0) { g_hookFixH = v; g_hookFixFrom = now + 300; g_hookFixUntil = now + 20000; g_hookFixLog = 0; }   // v1.24 (v1.41: hooks only)
                HookFire(0, v, "the stab (head at hook height)");
                return;
            }
        }
    } __except (1) { Log("hook kill: watch raised an exception"); g_hookWatchV = 0; return; }
    if ((int)(now - g_hookWatchUntil) >= 0) {
        Log("hook kill: no stab seen in 10 s (head got %.2f m up) - no hook blood", g_hookWatchMax);
        g_hookWatchV = 0;
    }
}
// v0.84.7: the 23 Meat1 wall hooks (out\next_build\hooks_meat1.json): mesh tip (x, z) + direction out of the wall
struct HookTip { float x, z, dx, dz; };
static const HookTip kHookTips[23] = {
    { -68.75f, 48.5f, -1, 0 }, { -68.75f, 50.5f, -1, 0 }, { -68.75f, 52.5f, -1, 0 }, { -68.75f, 38.5f, -1, 0 },
    { -68.75f, 40.5f, -1, 0 }, { -68.75f, 42.5f, -1, 0 }, { -68.75f, 0.5f, -1, 0 },  { -68.75f, 2.5f, -1, 0 },
    { -68.75f, 4.5f, -1, 0 },  { -68.75f, -9.5f, -1, 0 }, { -68.75f, -7.5f, -1, 0 }, { -68.75f, -5.5f, -1, 0 },
    { -88.625f, 12.25f, 0, -1 }, { -86.625f, 12.25f, 0, -1 }, { -84.625f, 12.25f, 0, -1 },
    { -88.625f, 7.25f, 0, -1 }, { -86.625f, 7.25f, 0, -1 }, { -84.625f, 7.25f, 0, -1 }, { -82.625f, 7.25f, 0, -1 },
    { -88.625f, 8.75f, 0, 1 },  { -86.625f, 8.75f, 0, 1 },  { -84.625f, 8.75f, 0, 1 },  { -82.625f, 8.75f, 0, 1 } };
// Deck test 7 (8 kills): the body's settled depth on the hook was the same on 6 hooks and ~10 cm deeper on 2 (the game
// does not put the thug exactly on the hotspot every time). After the stab the chest bone (male-spine1) is measured
// along the hook and the body is moved to the usual depth: spine1 15 cm out from the mesh tip (the 6 good kills).
// v0.84.8: test 8 measured spine1 0.229-0.233 m PAST the mesh tip on all 4 kills (the hook tip shows through the
// chest = right), so v0.84.7's 0.15 was never reached (no move). The usual depth is -0.23; the deeper outliers of
// test 7 (~10 cm) are -0.33.
static const float kHookDepth = -0.23f;
static int HookNearest(const float* p)
{
    int best = -1; float bd = 1.0f;
    for (int i = 0; i < 23; ++i) {
        float dx = p[0] - kHookTips[i].x, dz = p[2] - kHookTips[i].z, d = sqrtf(dx * dx + dz * dz);
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}
static DWORD HookResolve(DWORD* h)        // the living thug, or his corpse once the game swapped it (~1.4 s after the stab)
{
    DWORD ent = ((DWORD (__cdecl*)(DWORD))0x4A8D20)(*h);
    if (ent) return ent;
    DWORD pl = *(volatile DWORD*)0x6B70FC;
    DWORD c = pl ? *(volatile DWORD*)(pl + 0x87C) : 0;
    if (c && c != 0xFFFFFFFF && c != g_hookOldCorpse && (ent = ((DWORD (__cdecl*)(DWORD))0x4A8D20)(c))) { *h = c; return ent; }
    return 0;
}
// v1.24 (Deck test of hook test 13, 11 kills: head 0.58-0.59 m out from the hook on 8, 0.49 on 1, 0.66-0.68 on 2 = the
// game does not always line the thug up the same): the depth fix is back, but it waits until the body has SETTLED
// (chest depth unchanged for 0.6 s - while the kill animation plays the game re-places him every frame, test 9), then
// slides him to the usual depth over 0.3 s and checks 1 s later whether it held. Logged.
static void HookDepthTick()
{
    static float lastD = 99.0f, moveLeft = 0.0f; static DWORD stableSince = 0, moveEnd = 0, verifyAt = 0; static int phase = 0, hk = -1;
    if (!g_hookFixH) { phase = 0; return; }
    DWORD now = GetTickCount();
    if ((int)(now - g_hookFixFrom) < 0) return;
    if ((int)(now - g_hookFixUntil) >= 0) {
        if (phase == 0) Log("hook kill: depth - the body never settled (last %.3f m)", lastD);
        g_hookFixH = 0; phase = 0; lastD = 99.0f; return;
    }
    __try {
        DWORD ent = HookResolve(&g_hookFixH); if (!ent) return;
        float sp[3]; if (!HookBone(ent, "male-spine1", 0, 0, sp)) { Log("hook kill: depth - no male-spine1 bone"); g_hookFixH = 0; return; }
        int h = HookNearest(sp); if (h < 0) { if (g_hookFixLog++ < 1) Log("hook kill: depth - no hook within 1 m of the chest"); return; }
        const HookTip& t = kHookTips[h];
        float depth = (sp[0] - t.x) * t.dx + (sp[2] - t.z) * t.dz, err = depth - kHookDepth;
        {   // v1.36 diag (two normal kills ended at exactly -0.409 instead of -0.31): the depth every 100 ms from the
            // stab until settled, with the entity (the corpse swap shows as a new address) - where do the 10 cm come from?
            static DWORD tl = 0, tlEnt = 0; static int tlN = 0; static char tlBuf[600]; static int tlLen = 0;
            static DWORD tlKill = 0;
            if (g_hookFixFrom != tlKill) { tlKill = g_hookFixFrom; tlN = 0; tlLen = 0; tlBuf[0] = 0; tlEnt = 0; }   // a new kill
            if (now - tl >= 100 && tlN < 60) {
                tl = now; ++tlN;
                if (ent != tlEnt) { tlLen += snprintf(tlBuf + tlLen, sizeof(tlBuf) - tlLen, " [%08X]", ent); tlEnt = ent; }
                if (tlLen < (int)sizeof(tlBuf) - 12) tlLen += snprintf(tlBuf + tlLen, sizeof(tlBuf) - tlLen, " %.2f", depth);
            }
            if (phase == 0 && fabsf(depth - lastD) <= 0.004f && (int)(now - stableSince) >= 600) {
                Log("hook kill: depth timeline (100 ms steps):%s", tlBuf); tlN = 0; tlLen = 0; tlBuf[0] = 0; tlEnt = 0;
            }
        }
        if (phase == 0) {                                    // waiting for the body to stop moving
            if (fabsf(depth - lastD) > 0.004f) { lastD = depth; stableSince = now; return; }
            if ((int)(now - stableSince) < 600) return;
            // v1.25 (user: the slide after death does not look natural): measure + log only, the body is never moved.
            // v1.24 Deck log: all 13 kills settled at -0.307..-0.324 m = the stab depth is the same every time.
            (void)err; (void)moveLeft; (void)moveEnd; (void)verifyAt; (void)hk;
            {   // v1.26: which thug model + the clock time, to match the author's screenshots (fat / bulky jackets clip?)
                static int kills = 0; SYSTEMTIME st; GetLocalTime(&st);
                Log("hook kill #%d at %02d:%02d:%02d: %s on hook %d settled at %.3f m (measured only)",
                    ++kills, st.wHour, st.wMinute, st.wSecond, g_hookVictimName, h, depth);
            }
            g_hookFixH = 0; lastD = 99.0f; return;
            phase = 1; hk = h; moveLeft = -err; moveEnd = now + 300;
            Log("hook kill: depth on hook %d settled at %.3f m - sliding %.3f m to %.2f", h, depth, -err, kHookDepth);
            return;
        }
        if (phase == 1) {                                    // slide over 0.3 s
            float step = ((int)(moveEnd - now) <= 16) ? moveLeft : moveLeft * 0.25f;
            *(volatile float*)(ent + 0x1C) += step * kHookTips[hk].dx; *(volatile float*)(ent + 0x24) += step * kHookTips[hk].dz;
            moveLeft -= step;
            if (fabsf(moveLeft) < 0.001f) { phase = 2; verifyAt = now + 1000; }
            return;
        }
        if (phase == 2 && (int)(now - verifyAt) >= 0) {
            Log("hook kill: depth check 1 s later: %.3f m (%s)", depth, fabsf(depth - kHookDepth) <= 0.03f ? "held" : "the game moved him back");
            g_hookFixH = 0; phase = 0; lastD = 99.0f;
        }
    } __except (1) { Log("hook kill: depth fix raised an exception"); g_hookFixH = 0; phase = 0; }
}
static const float kHookPoolOut = 0.50f, kHookPoolSide = -0.15f;   // v0.84.8
static void HookFloorFwd(DWORD ent, float* f)   // the body's facing on the floor (model -Z = out of the wall)
{
    volatile float* R = (volatile float*)(ent + 0x28);
    f[0] = -R[6]; f[1] = 0; f[2] = -R[8];
    float l = sqrtf(f[0] * f[0] + f[2] * f[2]); if (l < 0.01f) { f[0] = 0; f[2] = 0; return; }
    f[0] /= l; f[2] /= l;
}
// v0.85 (user: a toggle in the Extended menu, Original / Extended, like the interrogations): [Gameplay] MeatHookKill.
// v0.86: the author meant the added BLOOD, not the kill - the kill is always on now (no menu row / INI key; the
// trigger code stays for the log line); the blood is [Gore] EnvKillBlood.
// Off = the 23 hook spots' triggers (Meat1.vpp, Hook_Impale_NN_Trigger, positions below) are marked used up (+0x250
// max uses = 0 - what 0x4F8BD0 checks), so no glow and no kill = the retail game. On = back to 1 (if not used).
int g_hookKillOn = 1;
static const float kHookTrig[23][3] = {
    { -69.337f, 0.979f, 48.432f },
    { -69.337f, 0.979f, 50.432f },
    { -69.337f, 0.979f, 52.432f },
    { -69.337f, 0.979f, 38.432f },
    { -69.337f, 0.979f, 40.432f },
    { -69.337f, 0.979f, 42.432f },
    { -69.337f, 0.979f, 0.432f },
    { -69.337f, 0.979f, 2.432f },
    { -69.337f, 0.979f, 4.432f },
    { -69.337f, 0.979f, -9.568f },
    { -69.337f, 0.979f, -7.568f },
    { -69.337f, 0.979f, -5.568f },
    { -88.557f, 0.979f, 11.663f },
    { -86.557f, 0.979f, 11.663f },
    { -84.557f, 0.979f, 11.663f },
    { -88.557f, 0.979f, 6.663f },
    { -86.557f, 0.979f, 6.663f },
    { -84.557f, 0.979f, 6.663f },
    { -82.557f, 0.979f, 6.663f },
    { -88.693f, 0.979f, 9.337f },
    { -86.693f, 0.979f, 9.337f },
    { -84.693f, 0.979f, 9.337f },
    { -82.693f, 0.979f, 9.337f }
};
static void HookTriggersTick()
{
    static DWORD next = 0; static int lastFound = -1, lastState = -1;
    DWORD now = GetTickCount();
    if ((int)(now - next) < 0) return;
    next = now + 1000;
    int found = 0, changed = 0;
    __try {
        DWORD tr = *(volatile DWORD*)(0x7EFA08 + 0x238);
        for (int guard = 0; tr && tr != 0x7EFA08 && guard < 8192; ++guard, tr = *(volatile DWORD*)(tr + 0x238)) {
            float x = *(volatile float*)(tr + 0x1C), y = *(volatile float*)(tr + 0x20), z = *(volatile float*)(tr + 0x24);
            bool hit = false;
            for (int k = 0; k < 23 && !hit; ++k)
                hit = fabsf(x - kHookTrig[k][0]) < 0.25f && fabsf(y - kHookTrig[k][1]) < 0.25f && fabsf(z - kHookTrig[k][2]) < 0.25f;
            if (!hit) continue;
            ++found;
            volatile int* mx = (volatile int*)(tr + 0x250); int fired = *(volatile int*)(tr + 0x24C);
            if (!g_hookKillOn && *mx != 0) { *mx = 0; ++changed; }
            else if (g_hookKillOn && *mx == 0 && fired == 0) { *mx = 1; ++changed; }
        }
    } __except (1) { found = -1; }
    if (found != lastFound || (found > 0 && (int)g_hookKillOn != lastState) || changed) {
        if (found > 0 || lastFound > 0)
            Log("hook kill: %d hook spot trigger(s) in this level - meat hook kill %s%s", found < 0 ? 0 : found,
                g_hookKillOn ? "ON (Extended)" : "OFF (Original)", changed ? " (switched now)" : "");
        lastFound = found; lastState = g_hookKillOn;
    }
}
// v1.28 (Deck: a fat thug clipped the rack bar - in test 12 fat thugs sat right): env_kills.tbl keeps ONE victim
// animation per group - the parser 0x4D63B7 stores every non-Punisher $Skel entry in the same slot (record +0x5C +
// 2*(0x1C + action)), so the last entry (male_ek_hookkill = normal thugs 6 cm deeper) played for fat thugs too. While
// the player holds a thug as a shield (+0x878, v1.33 - not +0x87C) in Meat1, the "Meat Hook Impale" group's victim slot is set to the
// original male_ek_tikikill.rfa for the fat models (entity.tbl: fat_male_standard) and to the hook anim for everyone
// else - the kill starts from the shield, so the slot is right when it starts. Anim id = (0x530B50(name) - 0xC9C988) / 0x48.
// v1.34 (Deck v1.33: with the runtime-looked-up tiki id 336 the fat thug stayed in the hostage pose - that id is not
// the one the level loaded): the env_kills.tbl parser's write of a victim anim slot (0x4D64A5, mov [ecx+edx*2+0x5C],
// ax) is detoured; when a slot that already holds an anim is overwritten (the Meat Hook group: fat entry first, then
// male_standard), the FIRST id is remembered = the fat thugs' anim exactly as the level loaded it.
static void PatchJmpOrCall(DWORD at, BYTE op, void* to, int total);
struct AnimAlt { DWORD rec; int idx; int first; };
static AnimAlt g_animAlt[16]; static int g_animAltN = 0;
static void __cdecl AnimSlotRecord(DWORD rec, int idx, int id)
{
    __try {
        int prev = *(volatile WORD*)(rec + 0x5C + idx * 2);
        if (idx >= 0x1C && prev != 0 && prev != 0xFFFF && prev != (id & 0xFFFF)) {
            AnimAlt a = { rec, idx, prev };
            if (g_animAltN < 16) g_animAlt[g_animAltN++] = a; else { memmove(g_animAlt, g_animAlt + 1, sizeof(AnimAlt) * 15); g_animAlt[15] = a; }
        }
    } __except (1) {}
}
static int AnimAltFor(DWORD rec, int idx)
{
    for (int i = g_animAltN - 1; i >= 0; --i) if (g_animAlt[i].rec == rec && g_animAlt[i].idx == idx) return g_animAlt[i].first;
    return -1;
}
static DWORD kAnimSlotRet = 0x4D64AA;
__declspec(naked) static void AnimSlotStub()   // at 0x4D64A5: ecx = record, edx = slot*0x1C + action, ax = anim id
{
    __asm {
        pushad
        movzx eax, ax
        push eax
        push edx
        push ecx
        call AnimSlotRecord
        add  esp, 12
        popad
        mov  word ptr [ecx + edx*2 + 0x5C], ax
        jmp  dword ptr [kAnimSlotRet]
    }
}
static void InstallAnimSlotCapture()
{
    static const BYTE o[5] = { 0x66, 0x89, 0x44, 0x51, 0x5C };
    if (memcmp((void*)0x4D64A5, o, 5)) { Log("hook kill: kill table anim write not as expected - fat thug anim off"); return; }
    PatchJmpOrCall(0x4D64A5, 0xE9, (void*)AnimSlotStub, 5);
    Log("hook kill: kill table anim capture installed");
}
static const char* kFatThugs[] = { "AG_Gnucci1", "AG_Yakuza1", "EL_Gnucci1", "IN_Truck_Driver1", "MC_Carlo_Gnucci", "MC_Micky_Ducka" };
static void HookAnimTick()
{
    static DWORD rec = 0; static volatile WORD* slot = nullptr; static int hookId = -1, tikiId = -1, lastWant = -2;
    __try {
        // v1.31 (Deck: v1.28 never found the group - records are matched by ORDINAL, record +0 = ordinal from
        // 0x4D1450(name), as EnvFxTick does; +4 is not the name)
        int n = *(volatile int*)0x7E2E14; if (n <= 0 || n > 64) { rec = 0; slot = nullptr; return; }
        static int ord = -1; static DWORD ordAt = 0;
        if (ord < 0 || GetTickCount() - ordAt > 3000) { ord = ((int (__cdecl*)(const char*))0x4D1450)("Meat Hook Impale"); ordAt = GetTickCount(); }
        {   // v1.99 (a player, Nov 26: tiki + meat hook kills missing, blowtorch fine): once per run, say in the log
            // whether the game loaded OUR tables (the group exists only there) - both kills live in them
            static int told = 0;
            if (!told) { told = 1;
                if (ord < 0) Log("tables: Extended Cut's tables are NOT loaded (no 'Meat Hook Impale' kill group) - the tiki torch and meat hook kills are OFF. Run Install.exe again (after the Gore Patch 3.7 US)");
                else Log("tables: Extended Cut's tables loaded ('Meat Hook Impale' = %d) - tiki torch and meat hook kills available", ord); }
        }
        if (ord < 0) { rec = 0; slot = nullptr; return; }
        DWORD found = 0;
        for (int i = 0; i < n; ++i) { DWORD r = *(volatile DWORD*)(0x7E2DC0 + i * 4); if (r && *(volatile int*)r == ord) { found = r; break; } }
        {   // v1.31 diag: once per level - the level's group records (ordinals) and the hook group's ordinal
            static DWORD lastFirst = 1;
            DWORD first = *(volatile DWORD*)0x7E2DC0;
            if (first != lastFirst) {
                lastFirst = first; char b[256]; int o = snprintf(b, sizeof(b), "hook kill: %d kill group record(s), ordinals", n);
                for (int i = 0; i < n && i < 24 && o < 230; ++i) { DWORD r = *(volatile DWORD*)(0x7E2DC0 + i * 4); o += snprintf(b + o, sizeof(b) - o, " %d", r ? *(volatile int*)r : -1); }
                Log("%s; 'Meat Hook Impale' = %d%s", b, ord, found ? " (found)" : "");
            }
        }
        if (found != rec) {                                  // (re)find the group after a level load
            rec = found; slot = nullptr; lastWant = -2;
            if (!rec) return;
            int act = -1;
            for (int i = 0; i < 0x1C; ++i) { const char* a = *(const char**)(0x6673A0 + i * 4); if (a && !strcmp(a, "int_amove_start")) { act = i; break; } }
            if (act < 0) { rec = 0; return; }
            slot = (volatile WORD*)(rec + 0x5C + 2 * (0x1C + act));
            hookId = (short)*slot;
            DWORD t = ((DWORD (__cdecl*)(const char*))0x530B50)("male_ek_tikikill.rfa");
            int runtimeId = t ? (int)((t - 0xC9C988) / 0x48) : -1;
            tikiId = AnimAltFor(rec, 0x1C + act);               // v1.34: the id the level loaded (captured at parse)
            if (tikiId == runtimeId || tikiId == hookId) tikiId = -1;   // same as v1.33's failing id -> stay off
            Log("hook kill: anim ids - normal thugs %d (hook), fat thugs %d (from the table load; runtime lookup %d)%s", hookId, tikiId, runtimeId,
                tikiId < 0 ? " - no separate fat anim: fat thugs keep the hook anim" : "");
        }
    } __except (1) { static int e1 = 0; if (e1++ < 3) Log("hook kill: anim - group lookup raised an exception"); rec = 0; slot = nullptr; return; }
    // v1.32 (Deck v1.31: the old single __try reset everything every frame - "anim ids" logged 16 000 times, the swap
    // never ran): each step guarded on its own; a bad / stale shield handle only skips this frame
    if (!slot || tikiId < 0 || hookId < 0) return;
    if (!g_holdingHostage) return;                                  // only while really holding a human shield
    char en[40] = ""; bool fat = false;
    __try {
        DWORD pl = *(volatile DWORD*)0x6B70FC; if (!pl) return;
        DWORD h = *(volatile DWORD*)(pl + 0x878);   // v1.33: +0x878 = the thug in the shield now (+0x87C = the last corpse)
        DWORD ve = (h && h != 0xFFFFFFFF) ? ((DWORD (__cdecl*)(DWORD))0x4A8D20)(h) : 0;
        if (!ve) return;
        const char* q = *(const char* volatile*)(ve + 0x260); int i = 0;
        if ((DWORD)q > 0x10000) {
            // info record +0 = the entity name, inline
            for (; i < 39 && q[i] >= 32 && q[i] < 127; ++i) en[i] = q[i];
        }
        en[i] = 0;
    } __except (1) { return; }
    for (const char* f : kFatThugs) if (en[0] && !_stricmp(en, f)) fat = true;
    int want = fat ? tikiId : hookId;
    __try {
        if ((short)*slot != want) {
            DWORD old; VirtualProtect((void*)slot, 2, PAGE_READWRITE, &old);
            *slot = (WORD)want;
        }
    } __except (1) { static int e2 = 0; if (e2++ < 3) Log("hook kill: anim - writing the victim anim slot failed"); return; }
    if (want != lastWant) { lastWant = want; Log("hook kill: holding %s - %s anim ready (slot now %d)", en[0] ? en : "?", fat ? "fat (tiki)" : "normal (hook)", (int)(short)*slot); }
}
// v1.37 DIAG (random kills 10 cm too deep, ~1 in 5, fixed at the stab): from the moment the player holds a shield in
// Meat1 until the stab, every 100 ms: Punisher x z facing, and the thug's offset in the PUNISHER's frame (forward /
// side) + his facing. Printed at the stab (or when the hold ends) as "hook kill: approach ..." lines.
static char g_apSmp[60][48]; static int g_apN = 0; static DWORD g_apLast = 0; static bool g_apOn = false;
static volatile bool g_apStab = false;                        // set by HookWatchTick at the stab
static void g_apStabSet() { g_apStab = true; }
static void HookApproachTick()
{
    DWORD now = GetTickCount();
    bool holding = g_holdingHostage;
    if (!g_apOn) {
        if (!holding) return;
        bool area = false; __try { area = HookArea(); } __except (1) {}
        if (!area) return;                                    // only at the Meat1 hooks
        g_apOn = true; g_apN = 0; g_apLast = 0; g_apStab = false;
    }
    bool done = g_apStab || g_apN >= 60 || (!holding && !g_hookWatchV && g_apN > 0 && now - g_apLast > 3000);
    if (done) {
        if (g_apN) {
            Log("hook kill: approach every 100 ms (Punisher x z yaw | thug forward side yaw, in the Punisher's frame)%s", g_apStab ? " - up to the stab" : "");
            char line[400];
            for (int i = 0; i < g_apN; i += 6) {
                int o = 0; line[0] = 0;
                for (int k = i; k < g_apN && k < i + 6; ++k) o += snprintf(line + o, sizeof(line) - o, " [%s]", g_apSmp[k]);
                Log("  %s", line);
            }
        }
        g_apOn = false; g_apN = 0; g_apStab = false; return;
    }
    if (now - g_apLast < 100) return;
    g_apLast = now;
    __try {
        DWORD pl = *(volatile DWORD*)0x6B70FC; if (!pl) return;
        DWORD h = g_hookWatchV ? g_hookWatchV : *(volatile DWORD*)(pl + 0x878);   // the kill victim once it started
        DWORD ve = (h && h != 0xFFFFFFFF) ? ((DWORD (__cdecl*)(DWORD))0x4A8D20)(h) : 0;
        volatile float* R = (volatile float*)(pl + 0x28);
        float px = *(volatile float*)(pl + 0x1C), pz = *(volatile float*)(pl + 0x24), fx = R[6], fz = R[8];
        float pyaw = atan2f(fx, fz) * 57.2958f;
        if (g_apN >= 60) return;
        if (ve) {
            float dx = *(volatile float*)(ve + 0x1C) - px, dz = *(volatile float*)(ve + 0x24) - pz;
            volatile float* V = (volatile float*)(ve + 0x28);
            snprintf(g_apSmp[g_apN], 48, "%.2f %.2f %.0f | %.2f %.2f %.0f", px, pz, pyaw, dx * fx + dz * fz, dx * fz - dz * fx, atan2f(V[6], V[8]) * 57.2958f);
        } else snprintf(g_apSmp[g_apN], 48, "%.2f %.2f %.0f | -", px, pz, pyaw);
        ++g_apN;
    } __except (1) {}
}
static int g_splatTest = -1;   // v1.45 dev: [Developer] SplatTest=1 casts the spike splat onto the floor 1 m ahead (laptop check)
static void SplatTestTick()
{
    if (g_splatTest < 0) { char di[MAX_PATH]; snprintf(di, MAX_PATH, "%s\\ExtendedCut.ini", g_dir); g_splatTest = GetPrivateProfileIntA("Developer", "SplatTest", 0, di); }
    if (g_splatTest != 1 && g_splatTest != 2) return;   // v1.49 dev: 2 = cast sideways into a wall (floor normals straight up look degenerate)
    static DWORD next = 0; DWORD now = GetTickCount();
    if (!next) next = now + 60000;
    if ((int)(now - next) < 0) return;
    next = now + 4000;
    __try {
        DWORD pl = *(volatile DWORD*)0x6B70FC; if (!pl) return;
        volatile float* R = (volatile float*)(pl + 0x28);
        static float pos[3], dir[3] = { 0.0f, -1.0f, 0.0f };
        pos[0] = *(volatile float*)(pl + 0x1C) - R[6] * 1.5f; pos[1] = *(volatile float*)(pl + 0x20) + 0.6f; pos[2] = *(volatile float*)(pl + 0x24) - R[8] * 1.5f;
        if (g_splatTest == 2) {   // from the chest, along the Punisher's right (side) vector, slightly down, 4 m
            pos[0] = *(volatile float*)(pl + 0x1C); pos[1] = *(volatile float*)(pl + 0x20) + 1.3f; pos[2] = *(volatile float*)(pl + 0x24);
            static int side = 1; side = -side;
            dir[0] = R[0] * side * 0.97f; dir[1] = -0.24f; dir[2] = R[2] * side * 0.97f;
        }
        volatile float* T = (volatile float*)0x61F188; float o0 = T[0], o1 = T[4], o2 = T[8];
        T[0] = g_splatTest == 2 ? 4.0f : 0.9f; T[4] = 0.9f; T[8] = 1.1f;   // test: big, to see it (still not visible on the laptop)
        *(volatile int*)0x6D8738 = *(volatile int*)0x676BCC;
        auto countW = []() -> int { int c = 0; DWORD h = *(volatile DWORD*)0x68AA38, r = h; while (r && c < 5000) { ++c; r = *(volatile DWORD*)(r + 0xD0); if (r == h) break; } return c; };
        int c0 = countW();
        ((void (__cdecl*)(int, float*, float*))0x41F0F0)(0, pos, dir);
        int c1 = countW();
        T[0] = o0; T[4] = o1; T[8] = o2;
        Log("splat test at %.2f %.2f %.2f - world decals %d -> %d, tex %08X %08X %08X", pos[0], pos[1], pos[2], c0, c1,
            *(volatile DWORD*)0x6D8708, *(volatile DWORD*)0x6D870C, *(volatile DWORD*)0x6D8710);
        {   DWORD h = *(volatile DWORD*)0x68AA38;
            if (h) { volatile float* f = (volatile float*)h;
                Log("splat test: head record %08X: %.2f %.2f %.2f | %.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f | +1C %08X +20 %08X +C4 %08X",
                    h, f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7], f[8], f[9], f[10], f[11], *(volatile DWORD*)(h + 0x1C), *(volatile DWORD*)(h + 0x20), *(volatile DWORD*)(h + 0xC4));
                DWORD pl = *(volatile DWORD*)0x6B70FC; volatile float* R2 = (volatile float*)(pl + 0x28);
                Log("splat test: Punisher at %.2f %.2f %.2f, rows %.2f %.2f %.2f / %.2f %.2f %.2f", *(volatile float*)(pl + 0x1C), *(volatile float*)(pl + 0x20), *(volatile float*)(pl + 0x24), R2[0], R2[1], R2[2], R2[6], R2[7], R2[8]); } }
        {   // diag: each gate of 0x41F0F0
            int gore = -9, room = -9; char ok = -9;
            __try { gore = ((int (__cdecl*)())0x462170)(); } __except (1) { gore = -7; }
            int tmr = *(volatile int*)0x6D8738, now2 = *(volatile int*)0x676BCC;
            static float a0[3], a1[3]; static BYTE hit[256];
            for (int k = 0; k < 3; ++k) { a0[k] = pos[k]; a1[k] = pos[k] + dir[k] * 0.9f; }
            __try { ((void (__cdecl*)())0x495310)(); } __except (1) { Log("splat diag: 495310 exception"); }
            __try { ok = ((char (__cdecl*)(float*, float*, BYTE*, int))0x544240)(a0, a1, hit, 0); } __except (1) { ok = -7; }
            float* hp = (float*)hit;
            __try { room = ((int (__cdecl*)(float*))0x4A2800)(hp); } __except (1) { room = -7; }
            Log("splat diag: gore %d, timer %d now %d, ray %d hit %.2f %.2f %.2f (+12: %.2f %.2f %.2f), room %08X",
                gore, tmr, now2, (int)ok, hp[0], hp[1], hp[2], hp[3], hp[4], hp[5], room);
        }
    } __except (1) { Log("splat test raised an exception"); }
}
// ---- v1.63: blood pool under the head after the gun interrogation kill (the 2004 Flashback video). The pool = mini.vpp
// ec_bloodpool.rxe (the Mansion bear trap's floor pool only, ds_bloodpool; installer / tools ec_gunpool.py). The game's
// effect list (effects.tbl, 0x6A1CD8 + id * 0x70, count [0x6B64F8], cap 750) gets an entry "ec_bloodpool" copied from
// env_kill_bear_trp (+0 name, +0x18 VFX file); its VFX is loaded on first use like the game does (0x50FB40 find,
// 0x50FC50(name, 0, 1, -1) load). The bear trap pool sits at (+0.15, +1.22) in its own frame from where it is spawned
// (see the hook pool), so it is spawned that much back with a plain frame. Re-spawned every 20 s, 5 times (~2 min).
struct GunPool { DWORD due, corpse; float pos[3]; DWORD room; int n; float frame[9]; };   // v1.145: + frame (kept)
static GunPool g_gunPools[8]; static int g_gunPoolN = 0;
static float g_poolLift = 0.03f;          // [Developer] PoolLift (m above the floor)
static int g_poolTestVk = 0;              // [Developer] PoolTestKey: a key that drops a pool 1.5 m in front of the Punisher
static int GunPoolId()
{
    typedef int (__cdecl* Find_t)(const char*);
    static int bad = 0;
    if (bad) return -1;
    __try {
        int id = ((Find_t)0x40E440)("ec_bloodpool");
        if (id >= 0) return id;
        int cnt = *(volatile int*)0x6B64F8, t = ((Find_t)0x40E440)("env_kill_bear_trp");
        BYTE* src = t >= 0 ? (BYTE*)(0x6A1CD8 + t * 0x70) : nullptr;
        if (!src || cnt <= t || cnt >= 750 || _stricmp((const char*)src, "env_kill_bear_trp") || _strnicmp((const char*)src + 0x18, "env_kill_bear_trp", 17)) {
            bad = 1; Log("gun pool: effect list not as expected (count %d, bear trap %d) - no pool", cnt, t); return -1;
        }
        BYTE* rec = (BYTE*)(0x6A1CD8 + cnt * 0x70);
        memcpy(rec, src, 0x70);
        memset(rec, 0, 0x18); strcpy((char*)rec, "ec_bloodpool");
        memset(rec + 0x18, 0, 0x48); strcpy((char*)rec + 0x18, "ec_bloodpool.rfe");     // as the game stores it
        // record: +0x54 / +0x58 sound / ambient (-1 = none), +0x60 = $Radius (the bear trap has 2 m: in normal play the
        // pool is not drawn when the camera is farther than that - seen only up close in its own kill; photo mode showed it)
        float r0 = *(float*)(rec + 0x60);
        if (r0 > 0.5f && r0 < 100.0f) *(float*)(rec + 0x60) = 30.0f;
        Log("gun pool: radius %.1f -> %.1f", r0, *(float*)(rec + 0x60));
        *(volatile int*)0x6B64F8 = cnt + 1;
        id = ((Find_t)0x40E440)("ec_bloodpool");
        Log("gun pool: effect \"ec_bloodpool\" added to the effect list as %d (was %d effects)", id, cnt);
        if (id < 0) bad = 1;
        return id;
    } __except (1) { bad = 1; Log("gun pool: effect setup raised an exception - no pool"); return -1; }
}
static bool GunPoolVfx(int id)
{
    const char* vfx = (const char*)(0x6A1CD8 + id * 0x70 + 0x18);
    typedef DWORD (__cdecl* FindV_t)(const char*, int);
    if (((FindV_t)0x50FB40)(vfx, -1) || ((FindV_t)0x50FB40)(vfx, (int)0xBAADF00D)) return true;
    ((void (__cdecl*)(const char*, int, int, int))0x50FC50)(vfx, 0, 1, -1);
    bool ok = ((FindV_t)0x50FB40)(vfx, -1) != 0;
    static int logs = 0;
    if (logs++ < 5) Log("gun pool: %s loaded from mini.vpp: %s", vfx, ok ? "yes" : "NO (mini.vpp without ec_bloodpool.rxe?)");
    return ok;
}
static void GunPoolPush(const float* head, DWORD room, DWORD corpse, DWORD due)
{
    if (g_gunPoolN >= 8) return;
    GunPool& g = g_gunPools[g_gunPoolN++];
    g.due = due; g.corpse = corpse; g.room = room; g.n = 0;
    for (int k = 0; k < 3; ++k) g.pos[k] = head[k];
    g.frame[0] = -1000.0f;                                       // v1.145: set at the first spawn
}
static void GunPoolNote(DWORD ent)
{
    float hp[3];
    if (!HookBone(ent, "male-head", 0, 0, hp)) for (int k = 0; k < 3; ++k) hp[k] = *(volatile float*)(ent + 0x1C + 4 * k);
    DWORD pl = *(volatile DWORD*)0x6B70FC;
    hp[1] = pl ? *(volatile float*)(pl + 0x20) : *(volatile float*)(ent + 0x20);        // the floor: the Punisher's feet
    GunPoolPush(hp, *(volatile DWORD*)(ent + 0x98), *(volatile DWORD*)(ent + 0x14), GetTickCount() + 1500);
}
static void GunPoolTick()
{
    {   // v1.63: the meat hook / tiki pool (env_kill_bear_trp) had the same 2 m draw range - the author's "puddle
        // disappears fast" (gone as soon as the kill camera left). 30 m for it too, once the effect list is there.
        static bool done = false;
        if (!done && *(volatile int*)0x6B64F8 > 0) {
            done = true;
            __try {
                int t = ((int (__cdecl*)(const char*))0x40E440)("env_kill_bear_trp");
                float* r = t >= 0 ? (float*)(0x6A1CD8 + t * 0x70 + 0x60) : nullptr;
                if (r && *r > 0.5f && *r < 10.0f) { Log("gun pool: env_kill_bear_trp draw range %.1f -> 30 m (hook / tiki pools)", *r); *r = 30.0f; }
            } __except (1) {}
        }
    }
    if (g_poolTestVk) {                                           // dev: drop one in front of the Punisher
        static bool was = false;
        bool k = (GetAsyncKeyState(g_poolTestVk) & 0x8000) != 0;
        DWORD pl = *(volatile DWORD*)0x6B70FC;
        if (k && !was && pl && !*(volatile BYTE*)0x736109) {     // not paused
            __try {
                float fw[3]; HookFloorFwd(pl, fw);
                float p[3] = { *(volatile float*)(pl + 0x1C) + fw[0] * 2.0f, *(volatile float*)(pl + 0x20), *(volatile float*)(pl + 0x24) + fw[2] * 2.0f };
                {   // dev: also throw 3 head-gib chunks 1 m ahead, 1.5 m up (the same spawn as Hook_GibPiece)
                    float cp[3] = { *(volatile float*)(pl + 0x1C) - fw[0], *(volatile float*)(pl + 0x20) + 1.5f, *(volatile float*)(pl + 0x24) - fw[2] };
                    DWORD fr[9]; for (int k = 0; k < 9; ++k) fr[k] = *(volatile DWORD*)(pl + 0x28 + 4 * k);
                    float ten = 10.0f, life = 15.0f; DWORD hm = ((DWORD (__cdecl*)(const char*))0x529E30)((const char*)0x6B72D0);
                    int keep = g_headChunks; if (!keep) g_headChunks = 3;
                    Hook_GibPiece(hm, *(DWORD*)&cp[0], *(DWORD*)&cp[1], *(DWORD*)&cp[2], fr[0], fr[1], fr[2], fr[3], fr[4], fr[5], fr[6], fr[7], fr[8],
                                  0x43, 0x2000, *(volatile DWORD*)0x61E95C, *(DWORD*)&ten, *(DWORD*)&life, 0, 0xFFFFFFFF, *(volatile DWORD*)0x6B6A04);
                    g_headChunks = keep;
                    Log("gun pool: test - a head piece + chunks thrown at %.2f %.2f %.2f", cp[0], cp[1], cp[2]); }
                // dev: one pool 3 m straight ahead (HookFloorFwd gives the Punisher's BACK direction)
                float pq[3] = { *(volatile float*)(pl + 0x1C) - fw[0] * 3.0f, p[1], *(volatile float*)(pl + 0x24) - fw[2] * 3.0f };
                GunPoolPush(pq, *(volatile DWORD*)(pl + 0x98), 0, GetTickCount());
                Log("gun pool: test pool at %.2f %.2f %.2f (Punisher %.2f %.2f %.2f, facing %.2f %.2f)", p[0], p[1], p[2],
                    *(volatile float*)(pl + 0x1C), *(volatile float*)(pl + 0x20), *(volatile float*)(pl + 0x24), fw[0], fw[2]);
                int ba = ((int (__cdecl*)(const char*))0x40E440)("blood_area");   // a known global effect at the same spot
                static float bp[3]; bp[0] = p[0]; bp[1] = p[1] + 0.3f; bp[2] = p[2];
                {   int bt = ((int (__cdecl*)(const char*))0x40E440)("env_kill_bear_trp");          // dev: the level's own pool, if any
                    static float tp[3]; tp[0] = *(volatile float*)(pl + 0x1C) + 2.0f; tp[1] = p[1]; tp[2] = *(volatile float*)(pl + 0x24) + 2.0f;
                    volatile float* R = (volatile float*)(pl + 0x28);
                    tp[0] -= (kHookPoolSide * R[0] + 1.22f * R[6]); tp[2] -= (kHookPoolSide * R[2] + 1.22f * R[8]);
                    if (bt >= 0) Log("gun pool: test env_kill_bear_trp (id %d) -> %d", bt, ((int (__cdecl*)(int, DWORD, DWORD, DWORD, DWORD, DWORD, int, DWORD))0x40E5C0)(bt, *(volatile DWORD*)(pl + 0x98), (DWORD)tp, pl + 0x28, 0, 0xFFFFFFFF, -1, 0xFFFFFFFF)); }
                if (ba >= 0) Log("gun pool: test blood_area -> %d", ((int (__cdecl*)(int, DWORD, DWORD, DWORD, DWORD, DWORD, int, DWORD))0x40E5C0)(ba, *(volatile DWORD*)(pl + 0x98), (DWORD)bp, pl + 0x28, 0, 0xFFFFFFFF, -1, 0xFFFFFFFF));
            } __except (1) {}
        }
        was = k;
    }
    if (!g_gunPoolN) return;
    DWORD now = GetTickCount();
    if (g_poolTestVk) { static DWORD t0 = 0; if (now - t0 > 2000) { t0 = now;
        int th = -2, tm = -2; __try { th = ((int (__cdecl*)(const char*))0x50BE30)("ds_bloodpool.tga"); tm = ((int (__cdecl*)(const char*))0x50BE30)("ds_bloodmist02.tga"); } __except (1) {}
        Log("gun pool: live effects %d, texture ds_bloodpool %d, ds_bloodmist02 %d", *(volatile int*)0x666DF8, th, tm); } }
    for (int i = 0; i < g_gunPoolN; ) {
        GunPool& g = g_gunPools[i];
        if ((int)(now - g.due) < 0) { ++i; continue; }
        __try {
            if (g.n == 0 && g.corpse) {                          // where the head ended up (the body fell after the shot)
                DWORD c = ((DWORD (__cdecl*)(DWORD))0x4A8D20)(g.corpse);
                float hp[3];
                if (c && HookBone(c, "male-head", 0, 0, hp)) { g.pos[0] = hp[0]; g.pos[2] = hp[2]; g.room = *(volatile DWORD*)(c + 0x98); }
            }
            int id = GunPoolId();
            if (id < 0 || !GunPoolVfx(id)) { g = g_gunPools[--g_gunPoolN]; continue; }
            if (*(volatile int*)0x666DF8 >= 0x38) { g.due = now + 1000; ++i; continue; }    // keep 8 effect slots free
            // v1.63: the frame of the Punisher (any upright frame works; the hook pool used the victim's) - pool offset
            // turned with it, as the hook code does
            // v1.145 (Deck 1.144: stump pools floating at hip height, tilted; "one puddle disappeared, a new one appeared"):
            // the Punisher's frame carries his AIM PITCH (the pool tilted and rose with the offset) and each re-spawn took
            // his frame of that moment (the pool jumped). Now: his YAW only (upright, flat), taken once and kept.
            static float pos[3], frame[9];
            if (g.frame[0] < -999.0f) {
                DWORD plf = *(volatile DWORD*)0x6B70FC;
                float rx = 1, rz = 0, fx = 0, fz = 1;              // his own right / forward rows, pitch removed
                if (plf) { rx = *(volatile float*)(plf + 0x28); rz = *(volatile float*)(plf + 0x30);
                           fx = *(volatile float*)(plf + 0x40); fz = *(volatile float*)(plf + 0x48); }
                float l = sqrtf(rx * rx + rz * rz), m = sqrtf(fx * fx + fz * fz);
                if (l < 0.01f || m < 0.01f) { rx = 1; rz = 0; fx = 0; fz = 1; l = m = 1; }
                rx /= l; rz /= l; fx /= m; fz /= m;
                float f[9] = { rx, 0, rz,  0, 1, 0,  fx, 0, fz };
                memcpy(g.frame, f, sizeof(f));
            }
            memcpy(frame, g.frame, sizeof(frame));
            pos[0] = g.pos[0] - (kHookPoolSide * frame[0] + 1.22f * frame[6]);
            pos[2] = g.pos[2] - (kHookPoolSide * frame[2] + 1.22f * frame[8]);
            pos[1] = g.pos[1] + g_poolLift;     // flat pool particles at floor height lose to the floor at low camera angles
            {   static float up[3]; up[0] = g.pos[0]; up[1] = g.pos[1] + 0.3f; up[2] = g.pos[2];   // the room at the pool spot
                int rm = 0; __try { rm = ((int (__cdecl*)(float*))0x4A2800)(up); } __except (1) { rm = 0; }
                if (g.n == 0) Log("gun pool: room from the body %08X, from the spot %08X", g.room, rm);
                if (rm) g.room = (DWORD)rm; }
            typedef int (__cdecl* Spawn_t)(int, DWORD, DWORD, DWORD, DWORD, DWORD, int, DWORD);
            int r = ((Spawn_t)0x40E5C0)(id, g.room, (DWORD)pos, (DWORD)frame, 0, 0xFFFFFFFF, -1, 0xFFFFFFFF);
            if (g.n < 2) Log("gun pool: pool under %.2f %.2f %.2f (spawn %d) -> %d, live effects %d", g.pos[0], g.pos[1], g.pos[2], g.n, r, *(volatile int*)0x666DF8);
            if (g_poolTestVk) {                                  // dev: is it still alive a few seconds later?
                static DWORD lastLog = 0;
                if (now - lastLog > 3000) { lastLog = now; DWORD eo = ((DWORD (__cdecl*)(DWORD))0x4A8D20)((DWORD)r); Log("gun pool: effect object %08X", eo); }
            }
            if (++g.n <= 11) { g.due = now + 10000; ++i; }       // v1.145: every 10 s (was 20 s: the old one faded first)
            else g = g_gunPools[--g_gunPoolN];
        } __except (1) { Log("gun pool: spawn raised an exception - dropped"); g = g_gunPools[--g_gunPoolN]; }
    }
}
static void HookFxTick()
{
    GunPoolTick();                                               // v1.63
    SplatTestTick();                                             // v1.45 dev
    HookAnimTick();                                              // v1.28
    if (*(volatile DWORD*)0x7E2E14) HookApproachTick();          // v1.37 diag
    HookWatchTick();                                             // v0.84.3
    HookDepthTick();                                             // v0.84.7
    HookTriggersTick();                                          // v0.85
    if (!g_hookFxN) return;
    DWORD now = GetTickCount();
    for (int i = 0; i < g_hookFxN; ) {
        HookFx e = g_hookFx[i];
        if ((int)(now - e.due) < 0) { ++i; continue; }
        g_hookFx[i] = g_hookFx[--g_hookFxN];
        __try {
            DWORD ent = ((DWORD (__cdecl*)(DWORD))0x4A8D20)(e.handle);
            // v0.84.5: ~1.4 s after the stab the living thug becomes a corpse. v0.84.10: only early on (the drip / pool run
            // for minutes; a corpse the game removed later must not jump to a newer kill's corpse)
            if (!ent && (e.kind == 7 ? e.n < 10 : e.kind == 3 ? e.n == 0 : true)) {
                DWORD pl = *(volatile DWORD*)0x6B70FC;
                DWORD c = pl ? *(volatile DWORD*)(pl + 0x87C) : 0;
                if (c && c != 0xFFFFFFFF && c != g_hookOldCorpse) ent = ((DWORD (__cdecl*)(DWORD))0x4A8D20)(c);
                if (ent) { for (int k = 0; k < g_hookFxN; ++k) if (g_hookFx[k].handle == e.handle) g_hookFx[k].handle = c; e.handle = c; }
            }
            if (!ent) { Log("hook kill: victim gone"); continue; }
            if (e.kind == 2) continue;                                       // v0.84.2: the game drops are off
            if (*(volatile int*)0x666DF8 >= 0x38 && e.kind != 2) continue;   // keep 8 of the 64 effect slots free
            DWORD room = *(volatile DWORD*)(ent + 0x98);
            typedef int (__cdecl* Spawn_t)(int, DWORD, DWORD, DWORD, DWORD, DWORD, int, DWORD);
            int skel = *(volatile int*)(ent + 0x248);
            if (e.kind == 0) {
                // v0.84.5: the neck point of the LIVING thug was 0 (wrong) and the corpse swap broke it - spawn at the
                // wound itself: head bone - 20 cm up, + 14 cm forward (the hook comes out of the upper chest)
                // v0.84.7: the exit wound = the chest bone, 10 cm up (the hook is at 2.0 m, spine1 at ~1.9) + 14 cm out
                // the front along the body's facing (test 7: head-based points sat behind the hook, in the rack)
                static float pos[3]; float fw[3];
                if (g_hookWoundId < 0 || !HookBone(ent, "male-spine1", 0, 0, pos)) continue;
                HookFloorFwd(ent, fw); pos[0] += fw[0] * 0.14f; pos[1] += 0.10f; pos[2] += fw[2] * 0.14f;
                int r = ((Spawn_t)0x40E5C0)(g_hookWoundId, room, (DWORD)pos, ent + 0x28, 0, 0xFFFFFFFF, -1, 0xFFFFFFFF);
                if (GoreLogOk()) Log("hook kill: wound spurt at %.2f %.2f %.2f -> %d", pos[0], pos[1], pos[2], r);
            } else if (e.kind == 4) {
                // v0.84.8: as the game spawns a quick-kill +Effect (0x4CBFBD): at the victim, his orientation, parented
                // to him on his skeleton's blood point ([0x6B7108 + skel * 0x2D0 + 0xD4]); where the spray comes out
                // is authored in qk_gullet.vfx
                if (g_hookSprayId < 0 || skel < 0) { Log("hook kill: qk_gullet not available (id %d)", g_hookSprayId); continue; }
                // v0.84.9: exactly as 0x4CBF98..0x4CBFD1: point = [[ent + 0x260] + 0xD4], LAST argument -1 (v0.84.8
                // passed the handle there -> exception every time, no spray), then effect +0x84 |= 0x2000
                DWORD si = *(volatile DWORD*)(ent + 0x260);
                int point = si ? *(volatile int*)(si + 0xD4) : -1;
                DWORD h = *(volatile DWORD*)(ent + 0x14);
                Log("hook kill: qk_gullet id %d on %08X, point %d", g_hookSprayId, h, point);
                int r = ((Spawn_t)0x40E5C0)(g_hookSprayId, room, ent + 0x1C, ent + 0x28, 0, h, point, 0xFFFFFFFF);
                DWORD eo = ((DWORD (__cdecl*)(DWORD))0x4A8D20)((DWORD)r);
                if (eo) *(volatile DWORD*)(eo + 0x84) |= 0x2000;
                Log("hook kill: qk_gullet spray -> %d", r);
            } else if (e.kind == 7) {
                // v0.84.10: one drip from 25 cm in front of the chest bone, 5 cm below it; splash on the floor every 3rd.
                // Fast at first, then slower: 20 x 0.35 s, 40 x 0.9 s, 40 x 2 s (~2 minutes)
                static float dp[3], fp[3]; float fw[3];
                if (g_hookDripId < 0 || !HookBone(ent, "male-spine1", 0, 0, dp)) { if (!e.n) Log("hook kill: no drip (id %d)", g_hookDripId); continue; }
                // v0.84.11 (test 11 screens: the drip column started at head height, a bit out in front of him): the
                // effect emits ~0.4 m above where it is placed -> 45 cm below the chest bone, 18 cm out (chest surface)
                // v1.44 (Deck screen 182053: on the tiki torch the spike comes out ~17 cm higher than the hook, up by the
                // collar - the drip started below it, in front of the belly): tiki drips start 17 cm higher
                // v1.46 (user: "set the blood drip closer to the stab wound"): tiki drips 13 cm out (on the chest at the
                // wound, not out on the spike) and 2 cm lower, so they start right under the wound
                {   float o = e.tiki ? 0.13f : 0.18f;
                    HookFloorFwd(ent, fw); dp[0] += fw[0] * o; dp[2] += fw[2] * o; dp[1] -= e.tiki ? 0.30f : 0.45f; }
                int r = ((Spawn_t)0x40E5C0)(g_hookDripId, room, (DWORD)dp, ent + 0x28, 0, 0xFFFFFFFF, -1, 0xFFFFFFFF);
                if (g_hookSplashId >= 0 && e.n % 3 == 0) {
                    DWORD pl = *(volatile DWORD*)0x6B70FC;
                    fp[0] = dp[0]; fp[2] = dp[2]; fp[1] = e.floorY > -999.0f ? e.floorY : pl ? *(volatile float*)(pl + 0x20) : 0.0f;
                    ((Spawn_t)0x40E5C0)(g_hookSplashId, room, (DWORD)fp, ent + 0x28, 0, 0xFFFFFFFF, -1, 0xFFFFFFFF);
                }
                if (e.n < 3 || e.n % 20 == 0) Log("hook kill: chest drip %d at %.2f %.2f %.2f -> %d", e.n, dp[0], dp[1], dp[2], r);
                if (e.n < 100) HookPush(GetTickCount() + (e.n < 20 ? 350 : e.n < 60 ? 900 : 2000), e.handle, 7, e.n + 1, e.floorY, e.tiki);
            } else if (e.kind == 8) {
                // v1.45 (user, Deck screen 185029: "paint the tip of the spike with blood"): the torch is level
                // geometry, so it can carry a floor / wall blood splat. 0x41F0F0(class, pos, dir) = the game's
                // splatter behind a shot victim: a ray from pos along dir (length [0x61F188 + class*4]) and, where it
                // hits level geometry, a world decal of size rand([0x61F198], [0x61F1A8]) * 0.5 (gore option on, at
                // most one per 250 ms). Class 0's ray / sizes are made spike-sized for the call and put back: a ray
                // straight down from above the spike, in front of the exit wound (the drip spot, user: "on the spike"),
                // 30 / 38 cm out from the chest bone. A miss paints nothing (the ray stops above the floor).
                static float sp[3], pos[3], dir[3] = { 0.0f, -1.0f, 0.0f }; float fw[3];
                if (!HookBone(ent, "male-spine1", 0, 0, sp)) continue;
                HookFloorFwd(ent, fw);
                float out = e.n == 0 ? 0.30f : 0.38f;
                pos[0] = sp[0] + fw[0] * out; pos[1] = sp[1] + 0.55f; pos[2] = sp[2] + fw[2] * out;
                volatile float* T = (volatile float*)0x61F188;
                float o0 = T[0], o1 = T[4], o2 = T[8];
                DWORD before = 0; __try { before = *(volatile DWORD*)0x6D8738; } __except (1) {}
                T[0] = 0.9f; T[4] = 0.14f; T[8] = 0.22f;
                // its 250 ms throttle [0x6D8738] starts at -1 (= never) and blocks every call until the game first sets
                // it - set it to "now" so this one goes through (the call itself sets the next 250 ms)
                __try { *(volatile int*)0x6D8738 = *(volatile int*)0x676BCC; } __except (1) {}
                __try { ((void (__cdecl*)(int, float*, float*))0x41F0F0)(0, pos, dir); } __except (1) { Log("tiki kill: spike splat raised an exception"); }
                T[0] = o0; T[4] = o1; T[8] = o2;
                (void)before;
                Log("tiki kill: spike blood splat %d - ray down from %.2f %.2f %.2f", e.n, pos[0], pos[1], pos[2]);
            } else if (e.kind == 5 || e.kind == 6) {
                // v0.84.9: free-standing game blood drops (as the game calls 0x41F5C0(-1, -1, &pos, n, 50 ms, 0.85, -1))
                // from 30 cm out in front of the chest bone (clear of the hook tip, which is ~23 cm out) at chest height
                static float dp[3]; float fw[3];
                if (!HookBone(ent, "male-spine1", 0, 0, dp)) continue;
                HookFloorFwd(ent, fw); dp[0] += fw[0] * 0.30f; dp[2] += fw[2] * 0.30f; dp[1] -= 0.05f;
                int n = e.kind == 5 ? 40 : 25, ms = e.kind == 5 ? 70 : 160;
                ((void (__cdecl*)(DWORD, int, float*, int, int, DWORD, int))0x41F5C0)(0xFFFFFFFF, -1, dp, n, ms, 0x3F59999A, -1);
                Log("hook kill: chest drip %d drops, %d ms apart, from %.2f %.2f %.2f", n, ms, dp[0], dp[1], dp[2]);
            } else if (e.kind == 1) {
                static float pos[3];
                if (g_hookMouthId < 0 || !HookMouth(ent, pos)) { Log("hook kill: mouth position not found"); continue; }
                int r = ((Spawn_t)0x40E5C0)(g_hookMouthId, room, (DWORD)pos, ent + 0x28, 0, 0xFFFFFFFF, -1, 0xFFFFFFFF);
                if (GoreLogOk()) Log("hook kill: mouth spurt at %.2f %.2f %.2f -> %d", pos[0], pos[1], pos[2], r);
            } else if (e.kind == 3) {
                // the bear trap's effect is placed at the victim's feet with his head ~1.45 m above (Mansion3,
                // male_ek_beartrap.rfa end pose): put it on the floor (the Punisher's feet height) under the head
                // v0.84.7 (test 7: the pool showed BEHIND the wall): env_kill_bear_trp is made for the Mansion bear
                // trap, spawned at the victim's feet when that kill starts; the victim then steps ~1.2 m forward into
                // the trap (FK male_ek_beartrap: feet (-0.05, 0.03) at the start, trap foot ~(0.10, 1.25) at the end),
                // so its drips + pool sit at model (+0.15, +1.22) from where it is spawned, turned with the body.
                // Spawn it that much back, so the pool lands on the floor 20 cm in front of the chest.
                static float pos[3]; float sp[3], fw[3];
                if (g_hookPoolId < 0) { Log("hook kill: env_kill_bear_trp not known (effect id %d)", g_hookPoolId); continue; }
                if (!HookBone(ent, "male-spine1", 0, 0, sp)) continue;
                HookFloorFwd(ent, fw);
                DWORD pl = *(volatile DWORD*)0x6B70FC;
                volatile float* R = (volatile float*)(ent + 0x28);
                // v0.84.8 (test 8: pool still touching the rack, the drip falling beside him on the wall side):
                // 30 cm further out, and the sideways part turned the other way (it doubled instead of cancelling)
                pos[0] = sp[0] + fw[0] * kHookPoolOut - (kHookPoolSide * R[0] + 1.22f * R[6]);
                pos[2] = sp[2] + fw[2] * kHookPoolOut - (kHookPoolSide * R[2] + 1.22f * R[8]);
                pos[1] = e.floorY > -999.0f ? e.floorY : pl ? *(volatile float*)(pl + 0x20) : *(volatile float*)(ent + 0x20);
                Log("hook kill: pool aimed at %.2f %.2f (chest %.2f %.2f) - spawned at %.2f %.2f", sp[0] + fw[0] * kHookPoolOut,
                    sp[2] + fw[2] * kHookPoolOut, sp[0], sp[2], pos[0], pos[2]);
                int r = ((Spawn_t)0x40E5C0)(g_hookPoolId, room, (DWORD)pos, ent + 0x28, 0, 0xFFFFFFFF, -1, 0xFFFFFFFF);
                Log("hook kill: bear-trap drip / pool at %.2f %.2f %.2f -> %d (%d)", pos[0], pos[1], pos[2], r, e.n);
                // v0.84.10 (user: the puddle disappears fast - the effect lasts ~28 s): spawn it again every 20 s, 5 more times
                if (e.n < 5) HookPush(GetTickCount() + 20000, e.handle, 3, e.n + 1, e.floorY, e.tiki);
            } else {
                if (skel < 0) continue;
                int point = *(volatile int*)(0x6B7108 + skel * 0x2D0 + 0xD4);
                static float pos[3];
                for (int k = 0; k < 3; ++k) pos[k] = *(volatile float*)(ent + 0x1C + 4 * k);
                ((void (__cdecl*)(DWORD, int, float*, int, int, DWORD, int))0x41F5C0)(e.handle, point, pos, 60, 70, 0x3F733333, -1);
                Log("hook kill: floor drops started (blood point %d, 60 drops, 70 ms apart)", point);
            }
        } __except (1) {
            Log("hook kill: effect %d (step %d) raised an exception - skipped", e.kind, e.n);
            // v1.43 (Deck: the drip stopped after an exception): the drip / pool chains go on with their next step
            if (e.kind == 7 && e.n < 100) HookPush(GetTickCount() + 900, e.handle, 7, e.n + 1, e.floorY, e.tiki);
            if (e.kind == 3 && e.n < 5) HookPush(GetTickCount() + 20000, e.handle, 3, e.n + 1, e.floorY, e.tiki);
        }
    }
}
// v1.118 QK PLACEMENT HELPER (user plans to place every quick-kill blood mark himself): in photo mode, X (save camera)
// also logs the quick kill in progress - game ms since the kill started (the clock the timed marks use), the victim's
// current animations, and the body point under the centre of the photo camera: the victim bone nearest to the aim
// line, the aim point in that bone's own frame and in the body's model space (the numbers a mark needs).
static DWORD g_qkPlaceVictim = 0, g_qkPlaceStart = 0;
static void LogQkPlacement(const float* cam, const float* fwd)
{
    __try {
        DWORD pl = *(volatile DWORD*)0x6B70FC; if (!pl) return;
        DWORD vh = *(volatile DWORD*)(pl + 0x878);
        if (!vh) vh = g_qkPlaceVictim;
        DWORD ent = vh ? ((DWORD (__cdecl*)(DWORD))0x4A9460)(vh) : 0;
        if (!ent) { Log("QK PLACE: no quick-kill victim right now (start a quick kill, then photo mode + X)"); return; }
        char key[64] = ""; DWORD rec = 0; QkKeyNow(key, sizeof(key), &rec);
        DWORD now = MarkClock();
        Log("QK PLACE: kill '%s', victim %08X, +%d ms since the kill started (game clock = frame %.1f at 30 fps)", key, vh,
            vh == g_qkPlaceVictim ? (int)(now - g_qkPlaceStart) : -1, vh == g_qkPlaceVictim ? (now - g_qkPlaceStart) / 33.333f : -1.0f);
        DWORD mesh = *(volatile DWORD*)(ent + 0x94);
        if (mesh) {                                                         // the animation tracks playing on the victim
            int nt = *(volatile int*)(mesh + 0x10);
            for (int i = 0; i < nt && i < 6; ++i) {
                DWORD tr = mesh + 0x14 + i * 0x2C; int idx = *(volatile int*)tr;
                const char* an = (idx >= 0 && idx < 0xC80) ? (const char*)(0xC9C988 + idx * 0x24) : "?";
                Log("QK PLACE:   anim %d '%.24s' track %08X %08X %08X %08X %08X %08X", i, an, *(volatile DWORD*)(tr + 4),
                    *(volatile DWORD*)(tr + 8), *(volatile DWORD*)(tr + 0xC), *(volatile DWORD*)(tr + 0x10), *(volatile DWORD*)(tr + 0x14), *(volatile DWORD*)(tr + 0x18));
            }
            ((void (__cdecl*)(DWORD))0x529800)(mesh);
            DWORD skel = *(volatile DWORD*)(mesh + 0x474), mats = *(volatile DWORD*)(mesh + 8);
            if (!skel || !mats) return;
            int n = *(volatile int*)(skel + 0x48) + *(volatile int*)(skel + 0x4C);
            DWORD recs = *(volatile DWORD*)(skel + 0x50);
            volatile float* R = (volatile float*)(ent + 0x28);
            float E[3] = { *(volatile float*)(ent + 0x1C), *(volatile float*)(ent + 0x20), *(volatile float*)(ent + 0x24) };
            int best = -1; float bestD = 1e9f, bestT = 0, bw[3] = { 0, 0, 0 };
            for (int i = 0; i < n && i < 80 && recs; ++i) {
                volatile float* m = (volatile float*)(mats + 0x30 * i);
                float w[3];
                for (int k = 0; k < 3; ++k) w[k] = m[9] * R[k] + m[10] * R[3 + k] + m[11] * R[6 + k] + E[k];
                float t = (w[0] - cam[0]) * fwd[0] + (w[1] - cam[1]) * fwd[1] + (w[2] - cam[2]) * fwd[2];
                if (t <= 0) continue;
                float c[3] = { cam[0] + fwd[0] * t - w[0], cam[1] + fwd[1] * t - w[1], cam[2] + fwd[2] * t - w[2] };
                float dd = sqrtf(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
                if (dd < bestD) { bestD = dd; best = i; bestT = t; for (int k = 0; k < 3; ++k) bw[k] = w[k]; }
            }
            if (best < 0) { Log("QK PLACE: no victim bone in front of the camera"); return; }
            float aim[3] = { cam[0] + fwd[0] * bestT, cam[1] + fwd[1] * bestT, cam[2] + fwd[2] * bestT };
            float rel[3] = { aim[0] - E[0], aim[1] - E[1], aim[2] - E[2] }, ms[3];
            for (int k = 0; k < 3; ++k) ms[k] = rel[0] * R[3 * k] + rel[1] * R[3 * k + 1] + rel[2] * R[3 * k + 2];   // world -> model (R transposed)
            volatile float* m = (volatile float*)(mats + 0x30 * best);
            float bm[3] = { ms[0] - m[9], ms[1] - m[10], ms[2] - m[11] }, bl[3];
            for (int k = 0; k < 3; ++k) bl[k] = bm[0] * m[3 * k] + bm[1] * m[3 * k + 1] + bm[2] * m[3 * k + 2];
            Log("QK PLACE: aim nearest bone '%.20s' (%.1f cm off the aim line, %.2f m from the camera); aim point in the "
                "bone's frame %.3f %.3f %.3f, in model space %.3f %.3f %.3f, world %.3f %.3f %.3f",
                (const char*)(recs + 0x88 * best + 0x6C), bestD * 100.0f, bestT, bl[0], bl[1], bl[2], ms[0], ms[1], ms[2], aim[0], aim[1], aim[2]);
        }
    } __except (1) { Log("QK PLACE: failed"); }
}
// every frame: a melee-item quick kill STARTS when [0x7D112C] (its env-kill group) is set with a new victim in the
// Punisher's quick-kill victim handle (+0x878). The hit times are frames from the start of the animation.
static void PropStartPoll()
{
    if (!g_goreKillWounds && !g_envKillBlood) return;   // v0.86: the hook kill's blood has its own switch
    DWORD g = 0, v = 0, ph = 0;
    __try {
        g = *(volatile DWORD*)0x7D112C;
        DWORD p = *(volatile DWORD*)0x6B70FC;
        if (p) { v = *(volatile DWORD*)(p + 0x878); ph = *(volatile DWORD*)(p + 0x14); }
    } __except (1) { return; }
    if (v && v != g_qkPlaceVictim) { g_qkPlaceVictim = v; g_qkPlaceStart = MarkClock(); }   // v1.118: placement helper
    if (g == g_propLastG && v == g_propLastV) return;
    g_propLastG = g; g_propLastV = v;
    if (!v || v == ph || v == g_propDoneV) return;
    bool alive = false; __try { alive = ((DWORD (__cdecl*)(DWORD))0x4A8D20)(v) != 0; } __except (1) {}
    if (!alive) return;
    if (g) {
        if (HookKillStart(g, v)) return;                    // v0.84: Meat1 hook kill (HookFire checks EnvKillBlood)
        if (!g_goreKillWounds) return;
        int id = -1; const KillMarks* k = PropKillOf(g, &id);
        if (k) PropSchedule(g, k, id, v, "the start");
        return;
    }
    if (!g_goreKillWounds) return;
    // v0.47: Slaughter Mode kills are timed from their start too (their grab-finish comes late, e.g. frame 108)
    char key[64]; DWORD rec = 0; QkKeyNow(key, sizeof(key), &rec);
    const KillMarks* k = KillMarksOf(key);
    if (!k) return;
    bool timed = false;
    for (const WMark& m : k->m) if (m.size > 0 && m.ms > 0) timed = true;
    if (!timed) return;   // v0.48: kills with measured hit times start here; the rest wait for the blood timer
    Log("gore: %s - marks timed from the start (victim %08X)", k->name, v);
    float jx = g_goreVary ? Jit(0.015f) : 0, jy = g_goreVary ? Jit(0.015f) : 0;
    DWORD now = GetTickCount();
    for (const WMark& m : k->m)
        if (m.size > 0 && g_schedN < 48) g_sched[g_schedN++] = { MarkClock() + (DWORD)m.ms, v, m, jx, jy, k->name };
    g_propDoneV = v;
}
// at grab-finish (Stub_QkDecal; for prop kills that is the END of the animation): if the start was missed, paint now
static bool PropKillCheck(DWORD victim)
{
    DWORD g = 0;
    __try { g = *(volatile DWORD*)0x7D112C; } __except (1) { g = 0; }
    if (!g || !g_goreKillWounds) return false;
    int id = -1; const KillMarks* k = PropKillOf(g, &id);
    if (!k) { if (GoreLogOk()) Log("gore: item / env quick kill, death effect id %d - no wound list", id); return false; }
    DWORD handle = 0; __try { handle = *(volatile DWORD*)(victim + 0x14); } __except (1) {}
    if (handle && handle != g_propDoneV) {   // start not caught: all marks now
        __try { *(volatile float*)(g + 0x50) = 0.0f; } __except (1) {}
        Log("gore: prop kill %s - start not caught, marks now", k->name);
        float jx = g_goreVary ? Jit(0.015f) : 0, jy = g_goreVary ? Jit(0.015f) : 0;
        DWORD now = GetTickCount();
        for (const WMark& m : k->m)
            if (m.size > 0 && g_schedN < 48) g_sched[g_schedN++] = { MarkClock(), handle, m, jx, jy, k->name };
        g_propDoneV = handle;
    }
    return true;
}
static bool __cdecl QkKillMarks(DWORD victim)
{
    if (!g_goreKillWounds || !victim) return false;
    if (PropKillCheck(victim)) return false;   // v0.47: prop kill scheduled; the record / env table marks are off or size 0
    char anim[64]; QkKeyNow(anim, sizeof(anim), nullptr);
    DWORD vh = 0; __try { vh = *(volatile DWORD*)(victim + 0x14); } __except (1) {}
    const KillMarks* k = KillMarksOf(anim);
    if (k && vh && vh == g_propDoneV) return true;   // v0.47: already scheduled from the kill's start
    if (!k) { if (GoreLogOk()) Log("gore: quick kill '%s' - no wound list, table decal as usual", anim); return false; }
    DWORD mesh = 0, handle = 0;
    __try { mesh = *(volatile DWORD*)(victim + 0x94); handle = *(volatile DWORD*)(victim + 0x14); } __except (1) {}
    if (!mesh || !DecalRoom(0.9f, 12)) { Log("gore: quick kill '%s' - no mesh / decal memory low, table decal as usual", anim); return false; }
    // v0.46.3: paint when the kill's blood starts, not at the grab: the game starts its blood-drop timer 0x7D3AF4
    // at the quick-kill start with the table's "first drop" ms (+Blood_particles 2nd value, record +0x60).
    int drops = 0, firstMs = 0;
    __try { DWORD rec = *(volatile DWORD*)0x7D1130; drops = *(volatile int*)(rec + 0x5C); firstMs = *(volatile int*)(rec + 0x60); } __except (1) {}
    g_pend.k = k; g_pend.handle = handle; g_pend.mesh = mesh; g_pend.tick = GetTickCount();
    g_pend.useTimer = drops > 0; g_pend.maxMs = (firstMs > 0 && firstMs < 6000) ? firstMs + 300 : 2500;
    strncpy(g_pend.anim, anim, sizeof(g_pend.anim) - 1);
    g_pend.active = true;
    if (GoreLogOk()) Log("gore: quick kill '%s' = %s: marks wait for the blood (%d drops, first at %d ms)", anim, k->name, drops, firstMs);
    GorePendingUpdate();   // the blood may already have started
    return true;
}
static __declspec(naked) void Stub_QkDecal()
{
    __asm {
        pushad
        push ebx
        call QkKillMarks
        add  esp, 4
        mov  [esp + 0x1C], eax           // pushad's eax slot
        popad
        test al, al
        jnz  skip
        mov  eax, dword ptr ds:[0x7D1130]   // the replaced instruction
        ret
    skip:
        add  esp, 4                      // drop our return address
        push 0x4CDB03                    // continue after the table decal
        ret
    }
}

// ---------------------------------------------------------------- v0.46: limits
// (1) body decal records 256 -> 1024: the array 0xC91610 is only used by the init 0x52EA60 (imm start 0x52EA73,
//     end 0x52EB09). (2) the decal vertex arena (bump allocator, 4 MB) was never reset: reset it whenever the
//     records are rebuilt (level load: jmp 0x52EA60 at 0x530911) and make it 16 MB if not allocated yet.
// (3) gib bursts / pieces per moment 4 -> 16 (counter 0x6B6A60; cmp imm8 at 0x411992, 0x4119F1, 0x411B37).
// (4) world (floor / wall) decals: one pool for bullet holes, wall spatter and floor drops (125 in .decals).
//     Bigger pool + "keep blood": bullet holes are removed / faded first.
static const int kBodyRecords = 1024;
static const DWORD kArenaBytes = 0x1000000;
static int g_goreWorld = 1;                     // [Gore] WorldBlood 0 Normal 125, 1 Large 300, 2 Huge 600
static const int kWorldCaps[3] = { 125, 300, 600 };
static int g_worldCapLive = 125, g_worldCapLess3 = 122;
static BYTE* g_worldArr = nullptr;
static int g_arenaResets = 0;
static int g_vbReleased = 0;   // (6) leak fix count

static __declspec(naked) void Stub_ArenaReset()
{
    __asm {
        mov  dword ptr ds:[0xC93638], 0
        inc  dword ptr [g_arenaResets]
        mov  eax, 0x52EA60
        jmp  eax
    }
}
static bool PatchImm32(DWORD at, DWORD expect, DWORD val, const char* what)
{
    if (*(DWORD*)at != expect) { Log("limits: %s at %08X not as expected (%08X) - skipped", what, at, *(DWORD*)at); return false; }
    DWORD old; VirtualProtect((void*)at, 4, PAGE_EXECUTE_READWRITE, &old);
    *(DWORD*)at = val;
    VirtualProtect((void*)at, 4, old, &old);
    return true;
}
static void PatchByte(DWORD at, BYTE expect, BYTE val, const char* what)
{
    if (*(BYTE*)at != expect) { Log("limits: %s at %08X not as expected (%02X) - skipped", what, at, *(BYTE*)at); return; }
    DWORD old; VirtualProtect((void*)at, 1, PAGE_EXECUTE_READWRITE, &old);
    *(BYTE*)at = val;
    VirtualProtect((void*)at, 1, old, &old);
}
static void PatchJmpOrCall(DWORD at, BYTE op, void* to, int total)   // op E8 / E9, rest NOPs
{
    DWORD old; VirtualProtect((void*)at, total, PAGE_EXECUTE_READWRITE, &old);
    BYTE* p = (BYTE*)at; p[0] = op; *(LONG*)(p + 1) = (LONG)((DWORD)to - (at + 5));
    for (int i = 5; i < total; ++i) p[i] = 0x90;
    VirtualProtect((void*)at, total, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, total);
}

// ---------------------------------------------------------------- v0.58: always play flashbacks (notes\RESEARCH_FLASHBACKS.md)
// Flashbacks start DURING an interrogation (0x4D04D0): once per level, Flashbacks_on 0x667415, not Punishment rules
// ([0x70E22C] != 2), a 50 % roll, then the level's 2 flashback ids (0x7421B0 + level * 0x3B8) are checked: the first
// one the player has NOT seen (player + 0x3C + id; the same 24 bytes = the Extras gallery unlocks) plays. When both are
// seen the loop at 0x4D09C1 falls through to the normal interrogation. With [Beta] AlwaysFlashbacks the end of that loop
// picks a seen one anyway (slot 0 / 1 alternating). Unseen ones still come first; the save / gallery is not touched; the
// gang check of the play path (0x4D0ACB) still applies (a Gnucci flashback needs a Gnucci thug).
int g_alwaysFlashbacks = 0;
static int g_betaInterrog = 0;           // v1.69: [Beta] Interrogation2004 (code at Hook_IntBreak)
static volatile int g_fbToggle = 0;
static DWORD kFbLoopTop = 0x4D09B0, kFbNone = 0x4D09CA, kFbPlay = 0x4D0ACB;
__declspec(naked) static void FbLoopStub()
{
    __asm {
        inc  ecx
        add  eax, 4
        cmp  ecx, 2
        jge  all_seen
        jmp  dword ptr [kFbLoopTop]
    all_seen:
        cmp  dword ptr [g_alwaysFlashbacks], 0
        je   none
        xor  dword ptr [g_fbToggle], 1
        mov  ecx, dword ptr [g_fbToggle]
        cmp  dword ptr [eax - 8 + ecx*4], 0
        jge  play
        xor  ecx, ecx
    play:
        jmp  dword ptr [kFbPlay]
    none:
        jmp  dword ptr [kFbNone]
    }
}
static void InstallAlwaysFlashbacks(const char* ini)
{
    g_alwaysFlashbacks = GetPrivateProfileIntA("Beta", "AlwaysFlashbacks", 0, ini) ? 1 : 0;
    g_betaInterrog = GetPrivateProfileIntA("Beta", "Interrogation2004", 0, ini) ? 1 : 0;   // v1.69
    g_reticle2004 = GetPrivateProfileIntA("Beta", "Reticle2004", 0, ini) ? 1 : 0;          // v1.77
    g_psBeta = GetPrivateProfileIntA("Beta", "PistolSlaughter2004", 0, ini) ? 1 : 0;
#ifdef EC_RELEASE
    g_psBeta = 0;   // release 0.4.0: not in this release
#endif        // v1.82
    g_psLookMode = GetPrivateProfileIntA("Beta", "PistolSlaughterLook", 0, ini) ? 1 : 0;    // v1.84
    g_psRetMode = GetPrivateProfileIntA("Beta", "PistolSlaughterReticle", 0, ini) ? 1 : 0;  // v1.85
    g_psNoPick = GetPrivateProfileIntA("Developer", "PistolSlaughterNoPick", 0, ini) ? 1 : 0; // v1.86 dev
    g_psIdleRing = GetPrivateProfileIntA("Beta", "PistolSlaughterIdleRing", 0, ini) ? 1 : 0;  // v1.87
    g_psStraight = GetPrivateProfileIntA("Beta", "PistolSlaughterStraightArms", 1, ini) ? 1 : 0;  // v1.88
    g_psMusic = GetPrivateProfileIntA("Beta", "PistolSlaughterMusic", 1, ini) ? 1 : 0;      // v1.89
    g_psCross = GetPrivateProfileIntA("Beta", "PistolSlaughterCrossAim", 1, ini) ? 1 : 0;   // v1.90
    g_psNormalQK = GetPrivateProfileIntA("Beta", "PistolSlaughterNormalQK", 1, ini) ? 1 : 0; // v1.91
    g_psRecoil = GetPrivateProfileIntA("Beta", "PistolSlaughterRecoil", 1, ini) ? 1 : 0;    // v1.89
    g_psArrows = GetPrivateProfileIntA("Beta", "PistolSlaughterArrows", 1, ini) ? 1 : 0;    // v1.89
    g_psSideLim = (float)GetPrivateProfileIntA("Beta", "PistolSlaughterArmReach", 120, ini);  // v1.97
    if (g_psSideLim < 60.0f) g_psSideLim = 60.0f; if (g_psSideLim > 150.0f) g_psSideLim = 150.0f;
    g_psTrans = GetPrivateProfileIntA("Beta", "PistolSlaughterTransitions", 1, ini) ? 1 : 0;  // v1.97
    g_psFlinchOn = GetPrivateProfileIntA("Beta", "PistolSlaughterFlinch", 1, ini) ? 1 : 0;    // v1.98
    g_psFlash = GetPrivateProfileIntA("Beta", "PistolSlaughterStartFlash", 0, ini) ? 1 : 0;  // v1.100
    g_psTgtBtn = GetPrivateProfileIntA("Beta", "PistolSlaughterTargetButtons", 1, ini) ? 1 : 0;   // v1.98
    g_psCam = GetPrivateProfileIntA("Beta", "PistolSlaughterCamera", 1, ini) ? 1 : 0;        // v1.98
    g_psHideOnFrank = GetPrivateProfileIntA("Beta", "PistolSlaughterHideMarksOnFrank", 1, ini) ? 1 : 0;   // v1.97
    g_psFireGap = GetPrivateProfileIntA("Beta", "PistolSlaughterFireGap", 450, ini);         // v1.89
    if (g_psFireGap < 0) g_psFireGap = 0; if (g_psFireGap > 3000) g_psFireGap = 3000;
    g_retHybrid = GetPrivateProfileIntA("Beta", "Reticle2004BarLook", 3, ini);   // v1.108: new key (old Reticle2004Hybrid=1 lines would keep the old look)
    if (g_retHybrid < 0 || g_retHybrid > 4) g_retHybrid = 3;   // v1.89 / v1.93 / v1.108 / v1.120 (3 = ring + dot, 4 = shotgun picture)
    { char sb[32]; GetPrivateProfileStringA("Beta", "Reticle2004TickLength", "1.4", sb, sizeof(sb), ini);   // v1.96
      g_retTickLen = (float)atof(sb); if (g_retTickLen < 0.5f) g_retTickLen = 0.5f; if (g_retTickLen > 3.0f) g_retTickLen = 3.0f; }
    { char sb[32]; GetPrivateProfileStringA("Beta", "Reticle2004TickOut", "6", sb, sizeof(sb), ini);   // v1.110
      g_retTickOut = (float)atof(sb); if (g_retTickOut < 0) g_retTickOut = 0; if (g_retTickOut > 16) g_retTickOut = 16; }
    { char sb[32]; GetPrivateProfileStringA("Beta", "Reticle2004RingSize", "1.0", sb, sizeof(sb), ini);
      g_retHybridScale = (float)atof(sb); if (g_retHybridScale < 0.25f) g_retHybridScale = 0.25f; if (g_retHybridScale > 4.0f) g_retHybridScale = 4.0f; }
    { char sb[32]; GetPrivateProfileStringA("Beta", "Reticle2004RingBrightness", "1.0", sb, sizeof(sb), ini);   // v1.125
      g_retRingBright = (float)atof(sb); if (g_retRingBright < 0.2f) g_retRingBright = 0.2f; if (g_retRingBright > 4.0f) g_retRingBright = 4.0f; }
    static const BYTE orig[9] = { 0x41, 0x83, 0xC0, 0x04, 0x83, 0xF9, 0x02, 0x7C, 0xE6 };
    static const BYTE play[6] = { 0x0F, 0x84, 0x0A, 0x01, 0x00, 0x00 };
    if (memcmp((void*)0x4D09C1, orig, 9) == 0 && memcmp((void*)0x4D09BB, play, 6) == 0) {
        PatchJmpOrCall(0x4D09C1, 0xE9, (void*)FbLoopStub, 9);
        Log("flashbacks: replay hook at 004D09C1 installed (AlwaysFlashbacks=%d)", g_alwaysFlashbacks);
    } else Log("flashbacks: code at 004D09C1 not as expected - replay option off");
}

// ---------------------------------------------------------------- v1.10: Punisher outfit + PC skin (notes\COSTUME_LOADER_RESEARCH.md)
// Every level file stores the Punisher's outfit: 0 jungle, 1 prison, 2 T-shirt, 3 trench coat (= the exe's table
// 0x666E88; entity.tbl indices resolved at 0x4B9440 into 0x7CF7F0..0x7CF7FC). 0x495A45 reads it from the level,
// 0x495A4A puts [0x7CF7F0 + i*4] into player +0x30 (old level versions: 0x495A5E -> trench coat). The exe runs
// coat-only code when player +0x30 == trench (coat draw anims, 0x4B1DE0 ...) - so a T-shirt has to be the real
// "punisher_tshirt" entity, not the T-shirt mesh inside the coat entity (Zoo test 1: shotgun / arm / rods / face).
// [Costume] Outfit: 0 = the level's own, 1 = trench coat, 2 = T-shirt. A different outfit than the level's needs
// that model, its face morphs and its textures somewhere the game finds them (level vpp or a global vpp); its
// textures come from the bank ec_outfit_trench.peg / ec_outfit_tshirt.peg (loaded here, missing = skipped by the
// game's own loader 0x50C8A0). Applies at the next level / checkpoint load.
// [Costume] PcSkin: 0 = the game's choice, 1 = none, 2 = GS, 3 = 1990 (EB), 4 = WM -> [0x667618] + 0x278 (the exe's
// "Unlock Skin" value: 1 GS / 2 EB / 3 WM, read at level load 0x49437F; only the T-shirt model wears it).
int g_outfit = 0, g_pcSkin = 0;
// v1.118 (user, Nov 22 approval): [Costume] PrisonJungleOwn 1 = prison and jungle levels keep their own outfit and
// textures (no Outfit override, no costume pictures); 0 = they get the picked outfit / costume like every level.
int g_pjOwn = 1;
static volatile int g_outfitLevel = -1, g_outfitUsed = -1;
static void PcSkinTick()   // every 1.5 s: the exe's skin value, read when a level loads
{
    if (g_pcSkin <= 0 || g_pcSkin > 4) return;
    __try {
        DWORD g = *(volatile DWORD*)0x667618;
        if (g && *(volatile int*)(g + 0x278) != g_pcSkin - 1) {
            Log("pc skin: %d -> %d (applies at the next level load)", *(volatile int*)(g + 0x278), g_pcSkin - 1);
            *(volatile int*)(g + 0x278) = g_pcSkin - 1;
        }
    } __except (1) {}
}

static volatile LONG g_outfitMissing = 0;   // v1.167: 1 = the picked outfit's files are not installed (menu hint)
static int __cdecl OutfitPick(int lvl)
{
    InterlockedIncrement(&g_playerLoads);   // v1.165: a level / checkpoint load (photo mode ends)
    PcSkinTick();   // also here: the pad tick (every 1.5 s) only runs with a controller
    int use = lvl;
    if (g_outfit == 1) use = 3; else if (g_outfit == 2) use = 2;
    if (g_pjOwn && (lvl == 0 || lvl == 1)) use = lvl;   // v1.118: prison / jungle keep their own
    if (use < 0 || use > 3) use = 3;
    if (use != lvl && (use == 2 || use == 3)) {
        const char* bank = use == 2 ? "ec_outfit_tshirt.peg" : "ec_outfit_trench.peg";
        // v1.17: 0x50C8A0 is the game's bank UNLOAD by name (v1.10-v1.16 called it = the bank was never loaded; a picked
        // costume hid that). Load = 0x50C910(name, 0, 0, -1, 1, 1, 0), the call the game uses for the PC-skin banks
        // (0x49636E); id -1 = unloaded with the level's other banks at level end (0x494290).
        auto bankIdx = [](const char* nm) -> int {   // loaded-bank table 0x811378 + i*0x24 (name first), count [0x83C3C8]
            __try {
                int n = *(volatile int*)0x83C3C8;
                for (int i = 0; i < n && i < 0x80; ++i) if (!_strnicmp((const char*)(0x811378 + i * 0x24), nm, strlen(nm))) return i;
            } __except (1) {}
            return -1;
        };
        int before = bankIdx("ec_outfit_");
        int r = -2;
        __try { r = ((int (__cdecl*)(const char*, int, int, int, int, int, int))0x50C910)(bank, 0, 0, -1, 1, 1, 0); }
        __except (1) { Log("outfit: loading %s failed", bank); }
        Log("outfit: texture bank %s - in the bank table before %d, after %d (load call %d)", bank, before, bankIdx("ec_outfit_"), r);
        // v1.54 (tester crash 0x528C0C, write to 00000054, at every level start with Outfit = coat / T-shirt): without the
        // installer part "outfits" the other outfit's model is not in mini.vpp - the object creator 0x4ADAA0 gets no
        // model (0x528D60 = 0) and 0x528BC0 writes its anim set into model+0x54. The part always adds the model files and
        // the texture bank together, and mini.vpp banks are in the bank table at level load (v1.17), so: no bank = no
        // model -> keep the level's own outfit.
        bool miss = bankIdx(use == 2 ? "ec_outfit_tshirt" : "ec_outfit_trench") < 0;
        InterlockedExchange(&g_outfitMissing, miss ? 1 : 0);
        if (miss) {
            static int warned = 0;
            if (warned++ < 3) Log("outfit: %s is not installed (installer part 'outfits' missing) - keeping the level's own outfit", bank);
            use = lvl;
        }
    }
    static const char* nm[4] = { "jungle", "prison", "T-shirt", "trench coat" };
    if (lvl != g_outfitLevel || use != g_outfitUsed)
        Log("outfit: level wants %s, using %s", (lvl >= 0 && lvl <= 3) ? nm[lvl] : "?", nm[use]);
    g_outfitLevel = lvl; g_outfitUsed = use;
    return use;
}
static DWORD kOutfitRet1 = 0x495A5A, kOutfitRet2 = 0x495A6C;
__declspec(naked) static void OutfitStub1()   // at 0x495A4A, eax = the level's outfit
{
    __asm {
        push eax
        call OutfitPick
        add  esp, 4
        mov  eax, dword ptr [eax*4 + 0x7CF7F0]
        mov  ecx, dword ptr ds:[0x7CF804]
        mov  dword ptr [ecx + 0x30], eax
        jmp  dword ptr [kOutfitRet1]
    }
}
__declspec(naked) static void OutfitStub2()   // at 0x495A5E, old level version = trench coat
{
    __asm {
        push 3
        call OutfitPick
        add  esp, 4
        mov  eax, dword ptr [eax*4 + 0x7CF7F0]
        mov  edx, dword ptr ds:[0x7CF804]
        mov  dword ptr [edx + 0x30], eax
        jmp  dword ptr [kOutfitRet2]
    }
}
// v1.11: with the T-shirt in a coat level the shotgun's left arm pointed away. pun.exe gives only the COAT Punisher
// the player hold for long guns; every other entity gets the NPC hold (left hand pinned to the weapon's "grip_1" tag,
// 0x416AB0 slots 5-7) at 0x4FEE47, 0x4FEFBC and 0x50543D (weapon types 0x1B / 0x20). Retail never shows a non-coat
// Punisher with a shotgun. When the plugin changed the outfit, the player counts as "coat" at those three checks.
static int __cdecl OutfitCoatLike(DWORD ent)
{
    __try {
        DWORD info = *(volatile DWORD*)(ent + 0x260);
        if (info == 0x6B7108 + *(volatile DWORD*)0x7CF7FC * 0x2D0) return 1;
        if (g_outfitUsed >= 0 && g_outfitUsed != g_outfitLevel && ((bool (__cdecl*)(DWORD))0x416920)(ent)) return 1;
    } __except (1) {}
    return 0;
}
// v1.17 (Deck test: empty thigh holsters with the T-shirt in coat levels): the three sites are really the game's
// HOLSTER code - 0x416AB0 hangs the holstered weapon mesh by its "grip_1" tag on prop slot 5 Prop_L_Hip / 6 Prop_R_Hip
// (pistols) or 7 Prop-Rifle-Back (long gun); the coat Punisher skips it (his coat hides them). 0x4FEE47 = pistols only
// -> no longer patched (pistols show in the T-shirt's thigh holsters again). 0x50543D -> only the long gun ([esi+0x4EC])
// is skipped. 0x4FEFBC (long gun) stays as in v1.11. The stubs keep ecx (the game's code there does not touch it).
static int __cdecl OutfitCoatLikeLong(DWORD ent, DWORD weapon)
{
    __try {
        DWORD info = *(volatile DWORD*)(ent + 0x260);
        if (info == 0x6B7108 + *(volatile DWORD*)0x7CF7FC * 0x2D0) return 1;   // the real coat: retail skip
        if (g_outfitUsed >= 0 && g_outfitUsed != g_outfitLevel && ((bool (__cdecl*)(DWORD))0x416920)(ent)
            && weapon && weapon == *(volatile DWORD*)(ent + 0x4EC)) return 1;    // changed outfit: long gun only
    } __except (1) {}
    return 0;
}
static DWORD kGripA_skip = 0x4FEE84, kGripA_npc = 0x4FEE61, kGripB_skip = 0x4FEFEC, kGripB_npc = 0x4FEFD8,
             kGripC_skip = 0x5054A5, kGripC_npc = 0x505459;
__declspec(naked) static void GripStubA()   // edi = entity
{
    __asm {
        push edi
        call OutfitCoatLike
        add  esp, 4
        test eax, eax
        jz   npc
        jmp  dword ptr [kGripA_skip]
    npc:
        jmp  dword ptr [kGripA_npc]
    }
}
__declspec(naked) static void GripStubB()   // esi = entity
{
    __asm {
        push ecx
        push esi
        call OutfitCoatLike
        add  esp, 4
        pop  ecx
        test eax, eax
        jz   npc
        jmp  dword ptr [kGripB_skip]
    npc:
        jmp  dword ptr [kGripB_npc]
    }
}
__declspec(naked) static void GripStubC()   // esi = entity (the weapon's owner), edi = weapon
{
    __asm {
        push ecx
        push edi
        push esi
        call OutfitCoatLikeLong
        add  esp, 8
        pop  ecx
        test eax, eax
        jz   npc
        jmp  dword ptr [kGripC_skip]
    npc:
        jmp  dword ptr [kGripC_npc]
    }
}
static void InstallOutfitGrip()
{
    static const BYTE a[26] = { 0xA1, 0xFC, 0xF7, 0x7C, 0x00, 0x8B, 0x8F, 0x60, 0x02, 0x00, 0x00, 0x69, 0xC0, 0xD0, 0x02, 0x00, 0x00,
                                0x05, 0x08, 0x71, 0x6B, 0x00, 0x3B, 0xC8, 0x74, 0x23 };
    static const BYTE b[28] = { 0x8B, 0x15, 0xFC, 0xF7, 0x7C, 0x00, 0x8B, 0x86, 0x60, 0x02, 0x00, 0x00, 0x69, 0xD2, 0xD0, 0x02, 0x00, 0x00,
                                0x81, 0xC2, 0x08, 0x71, 0x6B, 0x00, 0x3B, 0xC2, 0x74, 0x14 };
    static const BYTE c[28] = { 0x8B, 0x15, 0xFC, 0xF7, 0x7C, 0x00, 0x8B, 0x86, 0x60, 0x02, 0x00, 0x00, 0x69, 0xD2, 0xD0, 0x02, 0x00, 0x00,
                                0x81, 0xC2, 0x08, 0x71, 0x6B, 0x00, 0x3B, 0xC2, 0x74, 0x4C };
    if (memcmp((void*)0x4FEE47, a, 26) || memcmp((void*)0x4FEFBC, b, 28) || memcmp((void*)0x50543D, c, 28)) {
        Log("outfit: long-gun hold checks not as expected - the T-shirt keeps the NPC hold"); return;
    }
    // v1.20 (Deck test: with the T-shirt in a coat level the long gun vanished instead of going on his back): all three
    // holster checks are left as retail now - a non-coat Punisher holsters like in the T-shirt levels (pistols on the
    // hips, long gun on the back). The stubs stay for reference.
    (void)GripStubA; (void)GripStubB; (void)GripStubC;
    Log("outfit: holster checks left as the game has them (T-shirt: pistols on the hips, long gun on the back)");
}
// ---------------------------------------------------------------- v1.12: costume loader (notes\COSTUME_LOADER_RESEARCH.md,
// notes\PICKER_PLAN.md). <plugin folder>\Costumes\<name>\pun_tshirt_NN.dds / punps2_trenchNN.dds (any subset). The
// game uploads every named texture through UploadSlot 0x519500(slot) (bank load, re-point, GetTexIDByName); our detour
// makes the picture from the costume's .dds instead when a costume is picked (PC skins pun_(gs|eb|wm|bb)tshirt_NN_x
// count as pun_tshirt_NN). Live switch = re-upload the costume slots. Pictures never enter the level pool.
// Slot table 0x83C3D0 stride 0x2C: +0 name, +8 bank entry, +0x14 handle, +0x18 D3DFORMAT, +0x1C IDirect3DTexture8*,
// +0x20 / +0x24 u / v scale, +0x28 byte. Bind cache 0x6767F8[4]. Device [0x913C48]. Placeholder handle [0x67668C].
#ifndef MAKEFOURCC
#define MAKEFOURCC(a, b, c, d) ((DWORD)(BYTE)(a) | ((DWORD)(BYTE)(b) << 8) | ((DWORD)(BYTE)(c) << 16) | ((DWORD)(BYTE)(d) << 24))
#endif
struct CostumeTex { int w = 0, h = 0, mips = 0; DWORD fmt = 0; std::vector<BYTE> data; bool tried = false, ok = false; };
static std::vector<std::string> g_costumeNames; static std::vector<unsigned long long> g_fpTee, g_fpCoat;   // v1.23 look-alike fingerprints
static void CostumeFingerprint(const char* folder, unsigned long long* tee, unsigned long long* coat);          // folders with at least one .dds, sorted
int g_costumeSel = 0;                                    // 0 = level files (launcher), k = g_costumeNames[k-1]
static char g_costumeWanted[260] = "";                    // [Costume] Costume = folder name (kept even when missing)
static std::vector<std::pair<std::string, CostumeTex>> g_costumeCache;   // key -> picture of the current choice
static char __cdecl Upload_Trampoline_Default(int) { return 0; }
static char (__cdecl* g_origUpload)(int) = Upload_Trampoline_Default;
static bool g_costumeHooked = false;
static char g_costumeTestFrom[48] = "", g_costumeTestTo[32] = "";   // [Developer] CostumeTest = texture.tga>pun_tshirt_04
static int g_costumeMaxSize = 4096;
int g_costumeSkulls = 1;   // v1.19: [Costume] Skulls 1 = the in-game skulls follow the picked costume (its skull01 / skull_orng /
                           // meters_skull .dds), 0 = keep what Apply wrote
int g_costumeHudSkull = 1; // v1.139: [Costume] HudSkull 0 = the health-bar skull (meters_skull, also the score skull) stays the game's
static bool DdsLoad(const char* path, CostumeTex& t); static bool DdsParse(const std::vector<BYTE>& b, const char* path, CostumeTex& t);
#include "ec_costume_lib.h"   // v1.58: the Costume Launcher's library, read directly
static std::vector<std::pair<std::string, LibSrc>> g_libNow;   // v1.58: texture sources of the current choice (kit + Mix parts)
static void MixMoreLabel();   // v1.59
static bool LibBuildSafe(const std::string& key, const LibSrc& src, CostumeTex& t)
{
    __try { return LibBuild(key, src, t); } __except (1) { Log("costume library: making %s crashed", key.c_str()); return false; }
}
static void LibRefresh() { g_libNow = LibOn() ? LibResolve(g_costumeSel, true) : std::vector<std::pair<std::string, LibSrc>>(); }

static bool CostumeKey(const char* nm, char* key)          // slot name -> "pun_tshirt_NN" / "punps2_trenchNN", or false
{
    if (!nm) return false;
    char s[48]; int i = 0; for (; nm[i] && i < 47; ++i) s[i] = (char)tolower((unsigned char)nm[i]); s[i] = 0;
    if (g_costumeTestFrom[0] && !strcmp(s, g_costumeTestFrom)) { strcpy(key, g_costumeTestTo); return true; }
    auto two = [](const char* p) { return isdigit((unsigned char)p[0]) && isdigit((unsigned char)p[1]); };
    if (!strncmp(s, "pun_tshirt_", 11) && two(s + 11) && !strcmp(s + 13, ".tga")) { memcpy(key, s, 13); key[13] = 0; return true; }
    if (!strncmp(s, "punps2_trench", 13) && two(s + 13) && !strcmp(s + 15, ".tga")) { memcpy(key, s, 15); key[15] = 0; return true; }
    if (g_costumeSkulls) {                                   // v1.19: in-game skulls
        static const char* sk[4] = { "skull01_worn", "skull01", "skull_orng", "meters_skull" };
        for (const char* k : sk) {
            if (!g_costumeHudSkull && !strcmp(k, "meters_skull")) continue;   // v1.139: keep the game's health-bar skull
            size_t l = strlen(k); if (!strncmp(s, k, l) && !strcmp(s + l, ".tga")) { strcpy(key, k); return true; } }
    }
    // PC skins: pun_gstshirt_NN_x.tga etc.
    if (!strncmp(s, "pun_", 4) && !strncmp(s + 6, "tshirt_", 7) && two(s + 13) && !strcmp(s + 15, "_x.tga")) {
        snprintf(key, 16, "pun_tshirt_%c%c", s[13], s[14]); return true;
    }
    return false;
}
static void LibScanNames();   // v1.58
static void CostumeScan()
{
    g_costumeNames.clear();
    if (LibOn()) { LibScanNames(); return; }                 // v1.58: kits from the library
    char pat[MAX_PATH]; snprintf(pat, sizeof(pat), "%s\\Costumes\\*", g_dir);
    WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == '.') continue;
            char p2[MAX_PATH]; snprintf(p2, sizeof(p2), "%s\\Costumes\\%s\\*.dds", g_dir, fd.cFileName);
            WIN32_FIND_DATAA f2; HANDLE h2 = FindFirstFileA(p2, &f2);
            if (h2 != INVALID_HANDLE_VALUE) { FindClose(h2); g_costumeNames.push_back(fd.cFileName); }
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    std::sort(g_costumeNames.begin(), g_costumeNames.end(), [](const std::string& a, const std::string& b) { return _stricmp(a.c_str(), b.c_str()) < 0; });
    g_fpTee.assign(g_costumeNames.size(), 0); g_fpCoat.assign(g_costumeNames.size(), 0);   // v1.23
    for (size_t i = 0; i < g_costumeNames.size(); ++i) CostumeFingerprint(g_costumeNames[i].c_str(), &g_fpTee[i], &g_fpCoat[i]);
    g_costumeSel = 0;
    for (size_t i = 0; i < g_costumeNames.size(); ++i) if (!_stricmp(g_costumeNames[i].c_str(), g_costumeWanted)) g_costumeSel = (int)i + 1;
    Log("costume: %d costume folder(s) in Costumes\\, picked: %s", (int)g_costumeNames.size(),
        g_costumeSel ? g_costumeNames[g_costumeSel - 1].c_str() : (g_costumeWanted[0] ? "level files (the picked one is missing)" : "level files"));
}
// v1.23 (user: kits that differ only in the coat showed as the same costume several times while wearing the T-shirt):
// every folder gets a fingerprint of its T-shirt pictures and of its coat pictures (file names + sizes + first / last
// 4 KB). While a level runs with the T-shirt (coat), costumes with the same T-shirt (coat) pictures show ONCE in the
// menu - the first by name, shown "Name (+N)" - and costumes without any picture for that outfit are skipped.
static unsigned long long FpMix(unsigned long long h, const void* p, size_t n)
{
    const BYTE* b = (const BYTE*)p;
    for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ULL; }
    return h;
}
static void CostumeFingerprint(const char* folder, unsigned long long* tee, unsigned long long* coat)
{
    *tee = *coat = 0;
    std::vector<std::string> files;
    char pat[MAX_PATH]; snprintf(pat, sizeof(pat), "%s\\Costumes\\%s\\*.dds", g_dir, folder);
    WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do files.push_back(fd.cFileName); while (FindNextFileA(h, &fd));
    FindClose(h);
    std::sort(files.begin(), files.end(), [](const std::string& a, const std::string& b) { return _stricmp(a.c_str(), b.c_str()) < 0; });
    unsigned long long ht = 1469598103934665603ULL, hc = ht; int nt = 0, nc = 0;
    for (auto& f : files) {
        bool t = !_strnicmp(f.c_str(), "pun_tshirt_", 11), c = !_strnicmp(f.c_str(), "punps2_trench", 13);
        if (!t && !c) continue;
        char lo[64]; int i = 0; for (; f[i] && i < 63; ++i) lo[i] = (char)tolower((unsigned char)f[i]); lo[i] = 0;
        char fp[MAX_PATH]; snprintf(fp, sizeof(fp), "%s\\Costumes\\%s\\%s", g_dir, folder, f.c_str());
        unsigned long long x = FpMix(1469598103934665603ULL, lo, strlen(lo));
        if (FILE* fh = fopen(fp, "rb")) {
            // v1.30 (Deck: kits that differ only in the skull on the shirt were merged - v1.23 read only the first and
            // last 4 KB, the skull sits in the middle): 64 slices of 1 KB spread over the whole file
            BYTE buf[1024]; fseek(fh, 0, SEEK_END); long sz = ftell(fh); x = FpMix(x, &sz, sizeof(sz));
            for (int k = 0; k < 64; ++k) {
                long at = sz > 1024 ? (long)((long long)(sz - 1024) * k / 63) : 0;
                fseek(fh, at, SEEK_SET); size_t r = fread(buf, 1, sizeof(buf), fh); x = FpMix(x, buf, r);
                if (sz <= 1024) break;
            }
            fclose(fh);
        }
        if (t) { ht = FpMix(ht, &x, sizeof(x)); ++nt; } else { hc = FpMix(hc, &x, sizeof(x)); ++nc; }
    }
    *tee = nt ? ht : 0; *coat = nc ? hc : 0;
}
static int CostumeOutfitNow() { return (g_outfitUsed == 2 || g_outfitUsed == 3) ? g_outfitUsed : 0; }   // 2 T-shirt, 3 coat, 0 unknown
static unsigned long long CostumeFp(int sel, int outfit)
{
    if (sel <= 0 || sel > (int)g_fpTee.size()) return 0;
    return outfit == 2 ? g_fpTee[sel - 1] : g_fpCoat[sel - 1];
}
static bool CostumeShown(int sel)   // is this entry listed for the outfit he wears now?
{
    if (sel <= 0) return true;
    int o = CostumeOutfitNow(); if (!o) return true;
    unsigned long long f = CostumeFp(sel, o); if (!f) return false;                 // nothing for this outfit
    // look-alikes: the one with the SHORTEST name stands for the group (usually the base kit), ties -> first by name
    size_t L = g_costumeNames[sel - 1].size();
    for (int k = 1; k <= (int)g_fpTee.size(); ++k) {
        if (k == sel || CostumeFp(k, o) != f) continue;
        size_t Lk = g_costumeNames[k - 1].size();
        if (Lk < L || (Lk == L && k < sel)) return false;
    }
    return true;
}
static int CostumeSameCount(int sel)   // how many other costumes look the same for the current outfit
{
    int o = CostumeOutfitNow(); unsigned long long f = CostumeFp(sel, o); if (!o || !f) return 0;
    int n = 0; for (int k = 1; k <= (int)g_fpTee.size(); ++k) if (k != sel && CostumeFp(k, o) == f) ++n;
    return n;
}
static int CostumeStep(int sel, int dir)   // next listed entry (0 = level files), wraps round
{
    int cnt = (int)g_costumeNames.size() + 1;
    for (int i = 0; i < cnt; ++i) { sel = ((sel + dir) % cnt + cnt) % cnt; if (CostumeShown(sel)) return sel; }
    return 0;
}
static int CostumeCount(const char* folder, int* tee, int* coat)   // .dds files of one costume by kind
{
    *tee = *coat = 0;
    if (LibOn()) {                                           // v1.58: the current choice's library textures
        int n = 0; for (auto& e : g_libNow) { ++n; if (!e.first.compare(0, 11, "pun_tshirt_")) ++*tee; else if (!e.first.compare(0, 13, "punps2_trench")) ++*coat; }
        return n;
    }
    char p[MAX_PATH]; snprintf(p, sizeof(p), "%s\\Costumes\\%s\\*.dds", g_dir, folder);
    WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA(p, &fd); int n = 0;
    if (h == INVALID_HANDLE_VALUE) return 0;
    do { ++n; if (!_strnicmp(fd.cFileName, "pun_tshirt_", 11)) ++*tee; else if (!_strnicmp(fd.cFileName, "punps2_trench", 13)) ++*coat; } while (FindNextFileA(h, &fd));
    FindClose(h); return n;
}
static bool DdsParse(const std::vector<BYTE>& b, const char* path, CostumeTex& t);
static bool DdsLoad(const char* path, CostumeTex& t)
{
    FILE* f = fopen(path, "rb"); if (!f) return false;
    std::vector<BYTE> b; fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n > 128) { b.resize(n); if (fread(b.data(), 1, n, f) != (size_t)n) b.clear(); }
    fclose(f);
    return DdsParse(b, path, t);
}
static bool DdsParse(const std::vector<BYTE>& b, const char* path, CostumeTex& t)
{
    if (b.size() < 128 || memcmp(b.data(), "DDS ", 4)) { Log("costume: %s is not a DDS file", path); return false; }
    DWORD h = *(DWORD*)&b[12], w = *(DWORD*)&b[16], mips = *(DWORD*)&b[28], pff = *(DWORD*)&b[80], cc = *(DWORD*)&b[84],
          bits = *(DWORD*)&b[88], rm = *(DWORD*)&b[92], am = *(DWORD*)&b[104];
    if (!mips) mips = 1;
    DWORD fmt = 0; int blk = 0;
    if (pff & 4) {
        if (cc == MAKEFOURCC('D', 'X', 'T', '1')) { fmt = cc; blk = 8; }
        else if (cc == MAKEFOURCC('D', 'X', 'T', '3') || cc == MAKEFOURCC('D', 'X', 'T', '5')) { fmt = cc; blk = 16; }
    } else if (bits == 32 && rm == 0x00FF0000) fmt = (am || (pff & 1)) ? 21 : 22;   // A8R8G8B8 / X8R8G8B8
    if (!fmt) { Log("costume: %s - format not supported (use DXT1 / DXT5 / 32-bit)", path); return false; }
    if (w < 4 || h < 4 || (int)w > g_costumeMaxSize || (int)h > g_costumeMaxSize || (blk && ((w | h) & 3))) {
        Log("costume: %s - size %ux%u not usable (4..%d, DXT: multiple of 4)", path, w, h, g_costumeMaxSize); return false;
    }
    size_t need = 0; DWORD lw = w, lh = h; DWORD keep = 0;
    for (DWORD l = 0; l < mips; ++l) {
        size_t s = blk ? (size_t)((lw + 3) / 4) * ((lh + 3) / 4) * blk : (size_t)lw * lh * 4;
        if (128 + need + s > b.size()) break;
        need += s; ++keep; lw = lw > 1 ? lw / 2 : 1; lh = lh > 1 ? lh / 2 : 1;
    }
    if (!keep) { Log("costume: %s is cut short", path); return false; }
    t.w = (int)w; t.h = (int)h; t.mips = (int)keep; t.fmt = fmt; t.data.assign(b.begin() + 128, b.begin() + 128 + need);
    return true;
}
static void LibScanNames()   // v1.58: g_costumeNames = the library's kits ("Group / Name"), fingerprints for the look-alike check
{
    LibScan();
    for (auto& k : g_libKits) g_costumeNames.push_back(k.display);
    g_fpTee.assign(g_costumeNames.size(), 0); g_fpCoat.assign(g_costumeNames.size(), 0);
    for (size_t i = 0; i < g_libKits.size(); ++i) {
        unsigned long long ht = 1469598103934665603ULL, hc = ht; int nt = 0, nc = 0;
        for (auto& e : LibResolve((int)i + 1, false)) {
            unsigned long long x = LibSrcHash(e.first, e.second);
            if (!e.first.compare(0, 11, "pun_tshirt_")) { ht = FpMix(ht, &x, sizeof(x)); ++nt; }
            else if (!e.first.compare(0, 13, "punps2_trench")) { hc = FpMix(hc, &x, sizeof(x)); ++nc; }
        }
        g_fpTee[i] = nt ? ht : 0; g_fpCoat[i] = nc ? hc : 0;
    }
    g_costumeSel = 0;
    for (size_t i = 0; i < g_costumeNames.size(); ++i) if (!_stricmp(g_costumeNames[i].c_str(), g_costumeWanted)) g_costumeSel = (int)i + 1;
    if (!g_costumeSel && g_costumeWanted[0]) {               // an old picker folder name ("MAX - Steve Dillon - MAX") -> its kit
        for (size_t i = 0; i < g_libKits.size() && !g_costumeSel; ++i) {
            std::string pn = g_libKits[i].rel; for (size_t p = pn.find('/'); p != std::string::npos; p = pn.find('/', p + 3)) pn.replace(p, 1, " - ");
            if (!_stricmp(pn.c_str(), g_costumeWanted)) { g_costumeSel = (int)i + 1; Log("costume: old picker name '%s' = kit %s", g_costumeWanted, g_libKits[i].display.c_str()); }
        }
    }
    for (int i = 0; i < kMixMax; ++i) {
        if (i < (int)g_libParts.size()) snprintf(g_mixLabel[i], sizeof(g_mixLabel[i]), "%s%s", g_libParts[i].minor ? "   " : "", g_libParts[i].label.c_str());
        else g_mixLabel[i][0] = 0;
    }
    MixMoreLabel();   // v1.59
    LibRefresh();
    Log("costume: library %s - %d kit(s), picked: %s", g_libDir.c_str(), (int)g_costumeNames.size(),
        g_costumeSel ? g_costumeNames[g_costumeSel - 1].c_str() : (g_costumeWanted[0] ? "level files (the picked kit is missing)" : "level files"));
}
static CostumeTex* CostumeFor(const char* key)
{
    if (g_costumeSel <= 0 || g_costumeSel > (int)g_costumeNames.size()) return nullptr;
    for (auto& e : g_costumeCache) if (e.first == key) return e.second.ok ? &e.second : nullptr;
    g_costumeCache.push_back({ key, CostumeTex() });
    CostumeTex& t = g_costumeCache.back().second; t.tried = true;
    if (LibOn()) {                                           // v1.58: made from the library (cached in CostumeCache\)
        for (auto& e : g_libNow) if (e.first == key) {
            t.ok = LibBuildSafe(e.first, e.second, t);
            if (!t.ok) Log("costume library: %s could not be made - level texture kept", key);
            break;
        }
        return t.ok ? &t : nullptr;
    }
    char p[MAX_PATH]; snprintf(p, sizeof(p), "%s\\Costumes\\%s\\%s.dds", g_dir, g_costumeNames[g_costumeSel - 1].c_str(), key);
    if (GetFileAttributesA(p) == INVALID_FILE_ATTRIBUTES) return nullptr;
    t.ok = DdsLoad(p, t);
    if (t.ok) Log("costume: %s <- %s\\%s.dds (%dx%d, %d mip(s), %s)", key, g_costumeNames[g_costumeSel - 1].c_str(), key, t.w, t.h, t.mips,
                  t.fmt == 21 || t.fmt == 22 ? "32-bit" : t.fmt == MAKEFOURCC('D', 'X', 'T', '1') ? "DXT1" : "DXT5");
    return t.ok ? &t : nullptr;
}
static bool CostumeInstall(int slot, const CostumeTex& t)   // MAIN THREAD only
{
    __try {
        void** dev = *(void***)0x913C48; if (!dev) return false;
        void* tex = nullptr;
        typedef HRESULT (__stdcall* CT)(void*, UINT, UINT, UINT, DWORD, DWORD, DWORD, void**);
        if (((CT)(*(void***)dev)[0x50 / 4])(dev, t.w, t.h, t.mips, 0, t.fmt, 1 /*MANAGED*/, &tex) < 0 || !tex) {
            Log("costume: CreateTexture %dx%d failed - level texture kept", t.w, t.h); return false;
        }
        const BYTE* src = t.data.data(); int lw = t.w, lh = t.h;
        bool dxt = !(t.fmt == 21 || t.fmt == 22); int blk = t.fmt == MAKEFOURCC('D', 'X', 'T', '1') ? 8 : 16;
        for (int l = 0; l < t.mips; ++l) {
            int rows = dxt ? (lh + 3) / 4 : lh, rowb = dxt ? ((lw + 3) / 4) * blk : lw * 4;
            struct { INT Pitch; void* pBits; } lr = {};
            typedef HRESULT (__stdcall* LR)(void*, UINT, void*, const RECT*, DWORD);
            typedef HRESULT (__stdcall* UR)(void*, UINT);
            if (((LR)(*(void***)tex)[0x40 / 4])(tex, l, &lr, nullptr, 0) >= 0 && lr.pBits) {
                for (int r = 0; r < rows; ++r) memcpy((BYTE*)lr.pBits + (size_t)r * lr.Pitch, src + (size_t)r * rowb, rowb);
                ((UR)(*(void***)tex)[0x44 / 4])(tex, l);
            }
            src += (size_t)rows * rowb; lw = lw > 1 ? lw / 2 : 1; lh = lh > 1 ? lh / 2 : 1;
        }
        BYTE* s = (BYTE*)(0x83C3D0 + slot * 0x2C);
        void* old = *(void**)(s + 0x1C);
        *(int*)(s + 0x14) = slot; *(DWORD*)(s + 0x18) = t.fmt; *(void**)(s + 0x1C) = tex;
        *(float*)(s + 0x20) = 1.0f; *(float*)(s + 0x24) = 1.0f; *(s + 0x28) = 0;
        for (int st = 0; st < 4; ++st) ((volatile int*)0x6767F8)[st] = -2;
        if (old) ((ULONG (__stdcall*)(void*))(*(void***)old)[2])(old);
        return true;
    } __except (1) { Log("costume: texture upload for slot %d failed", slot); return false; }
}
static char __cdecl Hook_UploadSlot(int slot)
{
    static DWORD logged = 0;
    if (g_costumeSel > 0 && slot > 0) {
        const char* nm = nullptr; __try { nm = *(const char**)(0x83C3D0 + slot * 0x2C); } __except (1) {}
        char key[32];
        // v1.118: prison / jungle keep the level's own outfit. v1.126: but never skip skull01_worn - it is our own
        // slot (no game picture behind it), so a skipped upload = a white square on the enemy / hotspot skulls
        bool pj = g_pjOwn && (g_outfitLevel == 0 || g_outfitLevel == 1);
        if (nm && CostumeKey(nm, key) && (!pj || !_stricmp(key, "skull01_worn"))) {
            if (!logged) { logged = GetCurrentThreadId(); Log("costume: first costume upload on thread %lu (%s)", logged, nm); }
            CostumeTex* t = CostumeFor(key);
            if (t && CostumeInstall(slot, *t)) return 1;
        }
    }
    return g_origUpload(slot);
}
static int CostumeReuploadAll()   // MAIN THREAD: every slot with a costume name gets the current choice (or the level's)
{
    int n = 0;
    __try {
        int cnt = *(volatile int*)0x83C3C4, ph = *(volatile int*)0x67668C;
        BYTE* phEntry = (ph > 0 && ph < cnt) ? *(BYTE**)(0x83C3D0 + ph * 0x2C + 8) : nullptr;
        for (int i = 1; i < cnt && i < 0x2428; ++i) {             // v1.19: from 1 (the global skulls load early)
            BYTE* s = (BYTE*)(0x83C3D0 + i * 0x2C); const char* nm = *(const char**)s; char key[32];
            if (!nm) continue;
            if (!CostumeKey(nm, key)) {                          // v1.19: skulls switched to "Keep Apply's" -> put the game's back
                if (!_stricmp(nm, "skull01.tga") || !_stricmp(nm, "skull_orng.tga") || !_stricmp(nm, "meters_skull.tga")) { g_origUpload(i); ++n; }
                continue;
            }
            if (*(BYTE**)(s + 8) == phEntry && !(g_costumeSel > 0 && CostumeFor(key))) continue;   // bank gone: nothing to put back
            Hook_UploadSlot(i); ++n;
        }
    } __except (1) { Log("costume: re-upload stopped by an error"); }
    return n;
}
static void SkullEffectsTick(bool now);   // v1.19
// v1.58: Mix parts picks by NAME (part folder = style, skull file, shirt background file) - kept in the ini and across a
// "Reload costume files" (the library can change while the game runs)
static std::string MixNames(std::string* skull, std::string* shirt)
{
    std::string parts;
    for (int i = 0; i < kMixMax && i < (int)g_libParts.size(); ++i)
        if (g_mixSel[i] > 0)
            parts += (parts.empty() ? "" : "|") + g_libParts[i].folder + "=" + (g_mixSel[i] <= (int)g_libParts[i].styles.size() ? g_libParts[i].styles[g_mixSel[i] - 1] : std::string("<none>"));
    *skull = g_mixSkull == 0 ? "" : g_mixSkull > (int)g_libSkulls.size() ? "<none>" : g_libSkulls[g_mixSkull - 1];
    *shirt = g_mixShirt > 0 && g_mixShirt <= (int)g_libShirts.size() ? g_libShirts[g_mixShirt - 1] : "";
    return parts;
}
static void MixFromNames(const std::string& parts, const std::string& skull, const std::string& shirt)
{
    int keepCoat = g_mixCoat; MixReset(); g_mixCoat = keepCoat;   // v1.157: kept across a reload
    size_t i = 0;
    while (i < parts.size()) {
        size_t bar = parts.find('|', i); std::string one = parts.substr(i, bar == std::string::npos ? std::string::npos : bar - i);
        size_t eq = one.find('=');
        if (eq != std::string::npos) {
            int pi = LibPartIndex(one.substr(0, eq));
            if (pi >= 0 && pi < kMixMax) {
                std::string v = one.substr(eq + 1);
                if (v == "<none>") g_mixSel[pi] = (int)g_libParts[pi].styles.size() + 1;
                else { int st = LibStyleIndex(g_libParts[pi], v); if (st >= 0) g_mixSel[pi] = st + 1; }
            }
        }
        if (bar == std::string::npos) break; i = bar + 1;
    }
    if (skull == "<none>") g_mixSkull = (int)g_libSkulls.size() + 1;
    else for (size_t k = 0; k < g_libSkulls.size(); ++k) if (!_stricmp(g_libSkulls[k].c_str(), skull.c_str())) g_mixSkull = (int)k + 1;
    for (size_t k = 0; k < g_libShirts.size(); ++k) if (!_stricmp(g_libShirts[k].c_str(), shirt.c_str())) g_mixShirt = (int)k + 1;
}
static void CostumeChanged(bool rescan)   // menu: a new choice / reload files
{
    if (rescan) {
        std::string keep = g_costumeSel > 0 && g_costumeSel <= (int)g_costumeNames.size() ? g_costumeNames[g_costumeSel - 1] : "";
        if (!keep.empty()) strncpy(g_costumeWanted, keep.c_str(), sizeof(g_costumeWanted) - 1);
        std::string sk, sh, parts = LibOn() ? MixNames(&sk, &sh) : std::string();
        CostumeScan();
        if (LibOn()) { MixFromNames(parts, sk, sh); LibRefresh(); }
    } else {
        if (g_costumeSel > 0 && g_costumeSel <= (int)g_costumeNames.size()) strncpy(g_costumeWanted, g_costumeNames[g_costumeSel - 1].c_str(), sizeof(g_costumeWanted) - 1);
        else g_costumeWanted[0] = 0;
    }
    g_costumeCache.clear();
    LibRefresh();                                          // v1.58
    if (!g_costumeHooked) return;
    int n = CostumeReuploadAll();
    Log("costume: now %s - %d texture(s) re-uploaded", g_costumeSel ? g_costumeNames[g_costumeSel - 1].c_str() : "level files", n);
    SkullEffectsTick(true);                                // v1.19
}
static void CostumeReloadAction() { CostumeChanged(true); }
// v1.19: the WORN skull only where the author wants it - the skull over enemies you can interrogate (effect
// entity_interogate_eff = env_indicator.rxe, spawned at 0x418823) and the special-interrogation hotspots (env_kill_eff /
// env_kill_eff_smk .rxe; special kills = env_kill_eff02 with skull_orng = its own picture). These are 3D effects from
// mini.vpp whose texture handles live in the effect record: ring from [0x9101B4] (rec+0 next, rec+0x10 file name,
// rec+0x28 header: +0x10 count, +0x14 entries of 0x18 bytes, first dword = texture handle once resolved by 0x50FA20).
// Menus, score, HUD meter, loading pictures keep skull01 = the CLEAN skull. The worn picture gets its own texture slot
// "skull01_worn.tga" (GetTexIDByName 0x50C750 creates it and uploads it through our 0x519500 hook).
static int g_wornSlot = -1;
static int SkullEffectsSwap(int from, int to)
{
    int n = 0;
    __try {
        BYTE* head = *(BYTE**)0x9101B4; BYTE* rec = head; int guard = 0;
        while (rec && guard++ < 4000) {
            const char* nm = (const char*)(rec + 0x10);
            if (!_strnicmp(nm, "env_indicator", 13) || (!_strnicmp(nm, "env_kill_eff", 12) && _strnicmp(nm, "env_kill_eff02", 14))) {
                BYTE* hdr = *(BYTE**)(rec + 0x28);
                if (hdr) {
                    int cnt = *(int*)(hdr + 0x10); BYTE* e = *(BYTE**)(hdr + 0x14);
                    for (int i = 0; e && i < cnt && i < 64; ++i) if (*(int*)(e + i * 0x18) == from) { *(int*)(e + i * 0x18) = to; ++n; }
                }
            }
            rec = *(BYTE**)rec;
            if (rec == head) break;
        }
    } __except (1) { Log("costume: skull effects not reachable"); }
    return n;
}
static void SkullEffectsTick(bool now)   // MAIN THREAD
{
    static DWORD last = 0; static int applied = 0;   // 0 = clean in the effects, 1 = worn
    if (!g_costumeHooked || (!now && GetTickCount() - last < 1000)) return;
    last = GetTickCount();
    bool want = g_costumeSkulls && g_costumeSel > 0 && CostumeFor("skull01_worn");
    __try {
        int clean = ((int (__cdecl*)(const char*, int))0x50C750)("skull01.tga", -1);
        if (want && g_wornSlot < 0) {
            g_wornSlot = ((int (__cdecl*)(const char*, int))0x50C750)("skull01_worn.tga", -1);
            Log("costume: worn skull texture slot %d (clean skull01 = slot %d)", g_wornSlot, clean);
        }
        if (g_wornSlot <= 0 || clean <= 0) return;
        int n = want ? SkullEffectsSwap(clean, g_wornSlot) : SkullEffectsSwap(g_wornSlot, clean);   // also catches re-registered effects
        if (n || (want ? 1 : 0) != applied) {
            if (n) Log("costume: %s skull on %d effect picture(s) (enemy / hotspot skulls)", want ? "worn" : "clean", n);
            applied = want ? 1 : 0;
        }
    } __except (1) {}
}
static int g_costumeKeyVk = 0;   // [Costume] NextKey = keyboard key that steps to the next costume (live), empty = none
static void CostumeKeyTick()      // every frame (draw hook): main thread
{
    SkullEffectsTick(false);          // v1.19: worn skull on the enemy / hotspot effects (once a second)
    static bool was = false;
    if (!g_costumeKeyVk || !g_costumeHooked) return;
    bool k = false; HWND w = GetForegroundWindow(); DWORD pid = 0;
    if (w) GetWindowThreadProcessId(w, &pid);
    if (pid == GetCurrentProcessId()) k = (GetAsyncKeyState(g_costumeKeyVk) & 0x8000) != 0;
    if (k && !was) {
        g_costumeSel = CostumeStep(g_costumeSel, +1);            // v1.23: skips look-alikes for the current outfit
        CostumeChanged(false);
        Log("costume: key -> %s", g_costumeSel ? g_costumeNames[g_costumeSel - 1].c_str() : "level files");
    }
    was = k;
}
static int CoatLenFix(int v) { return v == 1 || v == 2 ? 3 : (v >= 0 && v <= 4 ? v : 0); }   // v1.163 (see g_coatLen)
static void InstallCostumeLoader(const char* ini)
{
    GetPrivateProfileStringA("Costume", "Costume", "", g_costumeWanted, sizeof(g_costumeWanted), ini);
    for (char* c = g_costumeWanted; *c; ++c) if (*c == ';') { *c = 0; break; }
    { size_t l = strlen(g_costumeWanted); while (l && (g_costumeWanted[l - 1] == ' ' || g_costumeWanted[l - 1] == '\t')) g_costumeWanted[--l] = 0; }
    g_costumeSkulls = GetPrivateProfileIntA("Costume", "Skulls", 1, ini) ? 1 : 0;   // v1.19
    g_costumeHudSkull = GetPrivateProfileIntA("Costume", "HudSkull", 1, ini) ? 1 : 0;   // v1.139
    g_costumeMaxSize = GetPrivateProfileIntA("Costume", "MaxSize", 4096, ini); if (g_costumeMaxSize < 256) g_costumeMaxSize = 256; if (g_costumeMaxSize > 8192) g_costumeMaxSize = 8192;
    char tst[96] = ""; GetPrivateProfileStringA("Developer", "CostumeTest", "", tst, sizeof(tst), ini);
    if (char* gt = strchr(tst, '>')) {
        *gt = 0; for (char* c = tst; *c; ++c) *c = (char)tolower((unsigned char)*c);
        strncpy(g_costumeTestFrom, tst, sizeof(g_costumeTestFrom) - 1); strncpy(g_costumeTestTo, gt + 1, sizeof(g_costumeTestTo) - 1);
        Log("costume: developer test - '%s' counts as %s", g_costumeTestFrom, g_costumeTestTo);
    }
    { char kb[32] = ""; GetPrivateProfileStringA("Costume", "NextKey", "", kb, sizeof(kb), ini);
      for (char* c = kb; *c; ++c) if (*c == ';' || *c == ' ') { *c = 0; break; }
      Target t = ParseTarget(kb); g_costumeKeyVk = t.kind == T_KEY ? t.value : 0;
      if (g_costumeKeyVk) Log("costume: key %s steps to the next costume", kb); }
    {   // v1.58: the Costume Launcher's library, read directly (else the old Costumes\ folders)
        std::string how; g_libDir = LibLocate(ini, &how);
        g_libSmoothDarks = GetPrivateProfileIntA("Costume", "SmoothDarks", 1, ini) ? 1 : 0;
        if (LibOn()) Log("costume library: %s (found via %s)", g_libDir.c_str(), how.c_str());
        else Log("costume library: not found (set [Costume] Library= in the ini) - using the Costumes folder");
    }
    CostumeScan();
    if (LibOn()) {
        char mp[1024] = "", ms[260] = "", mh[260] = "";
        GetPrivateProfileStringA("Costume", "MixParts", "", mp, sizeof(mp), ini);
        GetPrivateProfileStringA("Costume", "MixSkull", "", ms, sizeof(ms), ini);
        GetPrivateProfileStringA("Costume", "MixShirt", "", mh, sizeof(mh), ini);
        MixFromNames(mp, ms, mh); LibRefresh();
        g_mixCoat = GetPrivateProfileIntA("Costume", "MixCoatLength", 0, ini); if (g_mixCoat < 0 || g_mixCoat > 5) g_mixCoat = 0; if (g_mixCoat > 0) g_mixCoat = CoatLenFix(g_mixCoat - 1) + 1;   // v1.163   // v1.157
        if (MixChanged()) Log("costume: Mix parts - %d change(s) on top of the kit", MixChanged());
    }
    static const BYTE pro[11] = { 0x83, 0xEC, 0x34, 0x53, 0x8B, 0x5C, 0x24, 0x3C, 0x55, 0x56, 0x57 };
    if (memcmp((void*)0x519500, pro, 11)) { Log("costume: texture upload 0x519500 not as expected (another mod?) - costume loader off"); return; }
    BYTE* tr = (BYTE*)VirtualAlloc(nullptr, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!tr) return;
    memcpy(tr, (void*)0x519500, 8); tr[8] = 0xE9; *(LONG*)(tr + 9) = (LONG)(0x519508 - ((DWORD)tr + 13));
    FlushInstructionCache(GetCurrentProcess(), tr, 16);
    g_origUpload = (char (__cdecl*)(int))tr;
    PatchJmpOrCall(0x519500, 0xE9, (void*)Hook_UploadSlot, 8);
    g_costumeHooked = true;
    Log("costume: texture upload hook at 00519500 installed (MaxSize %d)", g_costumeMaxSize);
}

// v1.22 (Deck screen: T-shirt outfit, coat level -> the cutscene Punisher's coat skirt torn apart). In-level cutscenes
// use their own "trenchcoat" entity; at cutscene start 0x493C8F the game moves the ONE coat-cloth simulation to it
// (0x4B1DE0) - but only when the player wears the coat (player +0x30 == trench). With a changed outfit the cloth was
// never built (the T-shirt player cleared it at spawn), so the cutscene coat had no cloth. Now: changed outfit = the
// loop runs too, and an unbuilt cloth is BUILT on the cutscene Punisher (0x4B2DC0) instead of re-bound.
static int __cdecl OutfitChangedNow() { return g_outfitUsed >= 0 && g_outfitUsed != g_outfitLevel; }
static void __cdecl CoatBindCut(DWORD ent)
{
    __try {
        if (*(volatile int*)0x7C47CC == 0) {
            ((void (__cdecl*)(DWORD))0x4B2DC0)(ent);
            static int n = 0; if (n++ < 3) Log("outfit: cutscene coat - cloth built on the cutscene Punisher (%d particles)", *(volatile int*)0x7C47CC);
        } else ((void (__cdecl*)(DWORD))0x4B1DE0)(ent);
    } __except (1) { Log("outfit: cutscene coat cloth failed"); }
}
static DWORD kCutLoop = 0x493C9F, kCutSkip = 0x493CE7;
__declspec(naked) static void CutCoatStub()   // at 0x493C97: ecx = player +0x30
{
    __asm {
        cmp  ecx, dword ptr ds:[0x7CF7FC]
        je   go
        push ecx
        push edx
        call OutfitChangedNow
        pop  edx
        pop  ecx
        test eax, eax
        jz   skip
    go:
        jmp  dword ptr [kCutLoop]
    skip:
        jmp  dword ptr [kCutSkip]
    }
}
// v1.155 (user, Dec 6: "a shorter leather jacket"): [Costume] CoatLength 0 Retail, 1 Mid-thigh, 2 Jacket, 3 Short jacket.
// The coat is ONE model, punisher_trenchcoat.rxc, the same bytes in all 59 coat levels (360656 bytes). The mesh
// parser 0x5305C0(a1, header, model, data, size) is called from 0x528A3D with the raw file data, before anything is
// built from it. When the data is that exact file (size + FNV-1a), the skirt (291 vertices below the waist seam 1.17 m
// weighted to coat-tail bones; list in coat_length_data.h) is pulled up towards the waist and its width follows the
// coat's own flare, and the skirt strips' "ankle" coat bones become their "knee" parents (a shortened skirt would sit
// ABOVE the ankle pivots and swing the wrong way). Vertex = 44 bytes, position at +0. From the next level load.
#include "coat_length_data.h"
// v1.156 (Deck test of 1.155: nothing changed): the coat model is often loaded ONCE (mini.vpp outfit files at game start,
// or a level that keeps it), so a change in the menu never reached it. Now every parse of the coat file is remembered
// (model + its data) and the original skirt is saved; a change re-writes the data in place (the game reads the strip
// palettes from it) and copies the vertex block into each mesh piece's vertex buffer again (piece table [model+0x75C+0x68],
// stride 0x94, count [+0x3C]; piece = [+0x84]: +0x20 VB, +0x38 bytes, +0x40 source, filled at 0x530523).
int g_coatLen = 0;                // the default (Punisher's costume -> Coat length)
// v1.163 (user, Dec 7 coat test: keep only Retail, Short jacket renamed "Jacket", 2004 Beta): the numbers stay (0 Retail,
// 3 Jacket, 4 2004 Beta) so saved kits / ini still read; old 1 Mid-thigh / 2 Jacket become 3, the menus skip 1 and 2.
// (CoatLenFix is defined earlier - the Mix parts ini load uses it too)
// v1.157 (user: "only certain costumes with different coat lengths"): Mix parts "Coat length" (g_mixCoat) > the picked
// kit's own "coat_length" > the default above
static int CoatLenNow()
{
    if (g_mixCoat > 0 && g_mixCoat <= 5) return CoatLenFix(g_mixCoat - 1);
    if (const LibKit* k = LibKitOf(g_costumeSel)) if (k->coatLen >= 0) return CoatLenFix(k->coatLen);
    return CoatLenFix(g_coatLen);
}
static int   g_coatApplied = -1;
static float g_coatOrigV[sizeof(kCoatSkirtV) / sizeof(kCoatSkirtV[0])][3];
static BYTE  g_coatOrigPal[sizeof(kCoatPalAll) / sizeof(kCoatPalAll[0])];
static bool  g_coatHaveOrig = false;
static struct { BYTE* data; BYTE* model; } g_coatInst[8]; static int g_coatInstN = 0;
static const char* kCoatLenName[5] = { "Retail", "Jacket", "Jacket", "Jacket", "2004 Beta (long)" };   // v1.163
static void CoatShorten(BYTE* d, int sel)   // d = the coat file with the ORIGINAL skirt in place
{
    // v1.158 (user): 4 = the 2004 beta length (Nizzi sheet / 2004 trailer: hem ~1/3 lower, ~0.21 m; notes\BETA_ALPHA_COSTUME_NOTES.md).
    // Longer = the ankle coat bones still carry the hem (no bone swap), the flare goes on a little
    static const float hem[5] = { 0.f, 0.72f, 0.88f, 0.97f, 0.21f };
    if (sel <= 0 || sel > 4) return;
    const float W = 1.17f, H0 = 0.447f, f = (W - hem[sel]) / (W - H0);
    // v1.159 (user, Deck: the short lengths "puff out", wanted straight): for the short ones every coat-tail bone becomes
    // the pelvis - no cloth swing that was made for a long skirt (pelvis, not spine: the hem sits on the hips and
    // follows them; it also keeps the folded-away vertices with their cut-row vertex)
    const bool shortLen = sel <= 3;
    // v1.160 (user: "shorten it from the bottom up"): the short lengths are CUT - above the cut row the coat is the
    // retail coat; each skirt vertex below it moves onto its cut-row vertex (tables in coat_length_data.h), so the
    // triangles below collapse to nothing. No squeezed hem band, no flare change.
    if (shortLen) {
        const CoatCutPair* pr = sel == 1 ? kCoatCut1 : sel == 2 ? kCoatCut2 : kCoatCut3;
        size_t n = sel == 1 ? _countof(kCoatCut1) : sel == 2 ? _countof(kCoatCut2) : _countof(kCoatCut3);
        for (size_t i = 0; i < n; ++i) memcpy(d + kCoatVOff + 44 * pr[i].v, d + kCoatVOff + 44 * pr[i].to, 12);
        for (auto& e : kCoatPalAll) if (d[e.off] == e.from) d[e.off] = 1;   // 1 = pnsh-pelvis
        return;
    }
    const float sx = 0.111f, sz = 0.104f;
    for (unsigned short v : kCoatSkirtV) {
        float* p = (float*)(d + kCoatVOff + 44 * v);
        float t = W - p[1]; if (t <= 0) continue;
        float t2 = t * f;
        float rx = (0.24f + sx * t2) / (0.24f + 0.111f * t);
        float zc = 0.045f - 0.035f * t / 0.72f, zc2 = 0.045f - 0.035f * t2 / 0.72f;
        float rz = (0.175f + sz * t2) / (0.175f + 0.104f * t);
        p[0] *= rx; p[1] = W - t2; p[2] = zc2 + (p[2] - zc) * rz;
    }
}
static void CoatRestore(BYTE* d)
{
    if (!g_coatHaveOrig) return;
    for (size_t i = 0; i < sizeof(kCoatSkirtV) / sizeof(kCoatSkirtV[0]); ++i) memcpy(d + kCoatVOff + 44 * kCoatSkirtV[i], g_coatOrigV[i], 12);
    for (size_t i = 0; i < sizeof(kCoatPalAll) / sizeof(kCoatPalAll[0]); ++i) d[kCoatPalAll[i].off] = g_coatOrigPal[i];
}
static int __cdecl Hook_MeshParse(int a1, void* hdr, void* model, BYTE* data, int size)
{
    if (data && size == (int)kCoatRxcSize) {
        __try {
            if (*(DWORD*)data == 0x87128713) {
                DWORD h = 0x811C9DC5; for (int i = 0; i < size; ++i) h = (h ^ data[i]) * 0x01000193;
                if (h == kCoatRxcFnv) {
                    if (!g_coatHaveOrig) {
                        for (size_t i = 0; i < sizeof(kCoatSkirtV) / sizeof(kCoatSkirtV[0]); ++i) memcpy(g_coatOrigV[i], data + kCoatVOff + 44 * kCoatSkirtV[i], 12);
                        for (size_t i = 0; i < sizeof(kCoatPalAll) / sizeof(kCoatPalAll[0]); ++i) g_coatOrigPal[i] = data[kCoatPalAll[i].off];
                        g_coatHaveOrig = true;
                    }
                    int k = 0; while (k < g_coatInstN && g_coatInst[k].model != (BYTE*)model) ++k;
                    if (k == g_coatInstN) { if (g_coatInstN < 8) ++g_coatInstN; else k = 7; }
                    g_coatInst[k].data = data; g_coatInst[k].model = (BYTE*)model;
                    CoatShorten(data, CoatLenNow());
                    Log("coat length: coat model loaded (%p) - %s", model, kCoatLenName[CoatLenNow()]);
                } else { static int n = 0; if (n++ < 3) Log("coat length: a coat-sized model with other bytes (fnv %08X) - left alone", h); }
            }
        } __except (1) { Log("coat length: failed - model left as it was"); }
    }
    int r = ((int (__cdecl*)(int, void*, void*, BYTE*, int))0x5305C0)(a1, hdr, model, data, size);
    g_coatApplied = CoatLenNow();
    return r;
}
// every pad update (game thread): the menu changed the length -> re-write every loaded coat model
static void CoatLiveTick()
{
    int want = CoatLenNow();
    if (want == g_coatApplied || !g_coatInstN) { g_coatApplied = want; return; }
    g_coatApplied = want;
    int ok = 0, vbs = 0;
    for (int k = 0; k < g_coatInstN; ++k) {
        BYTE* d = g_coatInst[k].data; BYTE* m = g_coatInst[k].model;
        __try {
            if (!(*(volatile DWORD*)(m + 0x44) & 1) || *(BYTE**)(m + 0x75C + 0x48) != d || *(DWORD*)d != 0x87128713) continue;   // slot reused / freed
            CoatRestore(d); CoatShorten(d, want); ++ok;
            BYTE* hdr = m + 0x75C; int n = *(int*)(hdr + 0x3C); BYTE* arr = *(BYTE**)(hdr + 0x68);
            for (int i = 0; i < n && i < 64; ++i) {
                BYTE* piece = *(BYTE**)(arr + i * 0x94 + 0x84); if (!piece) continue;
                void** vb = *(void***)(piece + 0x20); DWORD bytes = *(DWORD*)(piece + 0x38); BYTE* src = *(BYTE**)(piece + 0x40);
                if (!vb || !src || src < d || src + bytes > d + kCoatRxcSize) continue;
                BYTE* p = nullptr;
                typedef HRESULT (__stdcall* Lock_t)(void*, UINT, UINT, BYTE**, DWORD); typedef HRESULT (__stdcall* Unlock_t)(void*);
                void** vt = *(void***)vb;
                if (((Lock_t)vt[11])(vb, 0, bytes, &p, 0) >= 0 && p) { memcpy(p, src, bytes); ((Unlock_t)vt[12])(vb); ++vbs; }
            }
        } __except (1) { Log("coat length: live change failed on model %p", m); }
    }
    Log("coat length: %s - %d coat model(s), %d vertex buffer(s) re-written", kCoatLenName[want], ok, vbs);
}
static void InstallOutfit()
{
    PatchCall(0x528A3D, (void*)Hook_MeshParse, 0x5305C0);   // v1.155: [Costume] CoatLength
    InstallOutfitGrip();   // v1.11
    static const BYTE cc[8] = { 0x3B, 0x0D, 0xFC, 0xF7, 0x7C, 0x00, 0x75, 0x48 };   // v1.22: cutscene coat cloth
    if (!memcmp((void*)0x493C97, cc, 8)) {
        PatchJmpOrCall(0x493C97, 0xE9, (void*)CutCoatStub, 8);
        PatchCall(0x493CD1, (void*)CoatBindCut, 0x4B1DE0);
        Log("outfit: cutscene coat cloth hook installed");
    } else Log("outfit: cutscene coat code not as expected - left alone");
    static const BYTE o1[16] = { 0x8B, 0x04, 0x85, 0xF0, 0xF7, 0x7C, 0x00, 0x8B, 0x0D, 0x04, 0xF8, 0x7C, 0x00, 0x89, 0x41, 0x30 };
    static const BYTE o2[14] = { 0x8B, 0x15, 0x04, 0xF8, 0x7C, 0x00, 0xA1, 0xFC, 0xF7, 0x7C, 0x00, 0x89, 0x42, 0x30 };
    if (memcmp((void*)0x495A4A, o1, 16) == 0 && memcmp((void*)0x495A5E, o2, 14) == 0) {
        PatchJmpOrCall(0x495A4A, 0xE9, (void*)OutfitStub1, 16);
        PatchJmpOrCall(0x495A5E, 0xE9, (void*)OutfitStub2, 14);
        Log("outfit: level outfit hook at 00495A4A installed (Outfit=%d, PcSkin=%d)", g_outfit, g_pcSkin);
    } else Log("outfit: code at 00495A4A not as expected - outfit choice off");
}
// world decal record (0xD8): +0x14 created time (float), +0x1C flags (0x40000000 = fading), +0x20 texture,
// list next +0xD0 / prev +0xD4, head = oldest [0x68AA38]
static DWORD g_bloodTex[16]; static int g_bloodTexN = 0; static bool g_bloodTexDone = false;
static bool IsBloodTex(DWORD t)
{
    if (!g_bloodTexDone) {
        g_bloodTexDone = true;
        __try {
            for (int i = 0; i < 12; ++i) g_bloodTex[g_bloodTexN++] = *(volatile DWORD*)(0x6D8708 + i * 4);
            g_bloodTex[g_bloodTexN++] = *(volatile DWORD*)0x61F1B8;
            g_bloodTex[g_bloodTexN++] = (DWORD)((int (__cdecl*)(const char*, int))0x50C750)("bloodsplat-drop.tga", -1);
            g_bloodTex[g_bloodTexN++] = (DWORD)((int (__cdecl*)(const char*, int))0x50C750)("all_blood_01.tga", -1);
        } __except (1) {}
        Log("limits: keep-blood rule knows %d blood textures", g_bloodTexN);
    }
    for (int i = 0; i < g_bloodTexN; ++i) if (g_bloodTex[i] == t) return true;
    return false;
}
static int g_keepBloodLogs = 0;
static DWORD __cdecl WorldPickRemove()   // replaces "mov ebx,[0x68AA38]" (the oldest) when the pool is full
{
    DWORD head = *(volatile DWORD*)0x68AA38;
    __try {
        DWORD p = head; int n = 0;
        while (p && n++ < 2000) {
            if (!IsBloodTex(*(volatile DWORD*)(p + 0x20))) {
                if (p != head && g_decalDiag && g_keepBloodLogs++ < 30) Log("limits: world decals full - removed a bullet hole, kept older blood");
                return p;
            }
            p = *(volatile DWORD*)(p + 0xD0);
            if (p == head) break;
        }
    } __except (1) {}
    return head;
}
static __declspec(naked) void Stub_WorldPickRemove()
{
    __asm {
        pushad
        call WorldPickRemove
        mov  [esp + 0x10], eax           // pushad's ebx slot
        popad
        ret
    }
}
static void __cdecl WorldFadeOne()   // replaces 0x40A1B0: start fading the oldest decal, bullet holes first
{
    DWORD head = *(volatile DWORD*)0x68AA38;
    if (!head) return;
    DWORD best[2] = { 0, 0 }; float bt[2] = { 3.0e38f, 3.0e38f };
    __try {
        DWORD p = head; int n = 0;
        do {
            DWORD fl = *(volatile DWORD*)(p + 0x1C);
            if (!(fl & 0x40000000)) {
                int b = IsBloodTex(*(volatile DWORD*)(p + 0x20)) ? 1 : 0;
                float t = *(volatile float*)(p + 0x14);
                if (t < bt[b]) { bt[b] = t; best[b] = p; }
            }
            p = *(volatile DWORD*)(p + 0xD0);
        } while (p && p != head && ++n < 2000);
        DWORD pick = best[0] ? best[0] : best[1];
        if (pick) *(volatile DWORD*)(pick + 0x1C) |= 0x40000000;
    } __except (1) {}
}
static __declspec(naked) void Stub_WorldCapFull()   // replaces "cmp [count],125" (then jne): equal or more = full
{
    __asm {
        push eax
        mov  eax, dword ptr ds:[0x68AA30]
        cmp  eax, dword ptr [g_worldCapLive]
        jl   notfull
        cmp  eax, eax                    // ZF = 1
        pop  eax
        ret
    notfull:
        test esp, esp                    // ZF = 0
        pop  eax
        ret
    }
}
static __declspec(naked) void Stub_WorldCapNear()   // replaces "cmp [count],122" (then jl)
{
    __asm {
        push eax
        mov  eax, dword ptr ds:[0x68AA30]
        cmp  eax, dword ptr [g_worldCapLess3]
        pop  eax
        ret
    }
}
static void __cdecl WorldInit()   // the pool is rebuilt (level load): apply the wanted size now
{
    int cap = kWorldCaps[(g_goreWorld >= 0 && g_goreWorld <= 2) ? g_goreWorld : 1];
    DWORD old; VirtualProtect((void*)0x40A376, 4, PAGE_EXECUTE_READWRITE, &old);
    *(DWORD*)0x40A376 = (DWORD)g_worldArr + cap * 0xD8;
    VirtualProtect((void*)0x40A376, 4, old, &old);
    g_worldCapLive = cap; g_worldCapLess3 = cap - 3;
    Log("limits: floor / wall decal pool rebuilt with %d slots (keep blood on); body decal arena resets so far: %d, decal buffers released: %d", cap, g_arenaResets, g_vbReleased);
}
// ---- v1.65: LIMIT MONITOR ([Developer] LimitMonitor=1, default on in test builds). Reads the game's own counters
// once a second (no game change) and logs the highest each limit reached: a summary every 5 minutes and at every level
// load (= the end of the last level), plus one line the moment a pool is full (at most one per pool per 10 s).
// Addresses: notes\RESEARCH_LIMITS.md 3.1 / 3.2, notes\RAGDOLL_RESEARCH_2026-11-24.md.
static int g_limitMon = 1;
static int g_limitMin = 5;            // [Developer] LimitSummaryMinutes
struct LimitStat { const char* name; int peak, full; DWORD lastFull; int now; };
enum { LM_EFFECT, LM_PHYS, LM_CORPSE, LM_ITEM, LM_RAGDOLL, LM_NORAG, LM_DROPS, LM_GIBS, LM_WORLD, LM_BODYREC, LM_ARENA, LM_LEVEL, LM_N };
static LimitStat g_lim[LM_N] = {
    { "live effects" }, { "physics pieces (Colliding_mesh)" }, { "corpses" }, { "items" }, { "ragdolls" },
    { "bodies left without a ragdoll" }, { "blood drop makers" }, { "gib pops at once" }, { "floor / wall marks" },
    { "body mark records" }, { "body mark memory KB" }, { "level memory KB" } };
static int g_limCap[LM_N];
static DWORD g_limSince = 0, g_limLastSum = 0, g_limLastTick = 0;
static int ImmCap(DWORD a, int dflt) { __try { int v = *(volatile BYTE*)a; return v > 0 ? v : dflt; } __except (1) { return dflt; } }
static int LimitUsed(int i, int* cap)
{
    switch (i) {
    case LM_EFFECT:  *cap = ImmCap(0x4AD8F1, 64); return *(volatile int*)0x666DF8;
    case LM_PHYS:    *cap = ImmCap(0x4AD7DF, 50); return *(volatile int*)0x628598;
    case LM_CORPSE:  *cap = ImmCap(0x4AD6BC, 64); return *(volatile int*)0x641FB8;
    case LM_ITEM:    *cap = ImmCap(0x4AD786, 96); return *(volatile int*)0x6512D8;
    case LM_RAGDOLL: { *cap = 3; int n = 0; for (int s = 0; s < 3; ++s) if (*(volatile DWORD*)(0x10FE938 + s * 0x730)) ++n; return n; }
    case LM_NORAG: {     // corpses in use (vtable 0x5FF528) flagged "missed a ragdoll slot" (+0x664 bit 0x80000)
        *cap = 0; int n = 0;
        for (int c = 0; c < 64; ++c) { DWORD p = 0x6285A0 + c * 0x668; if (*(volatile DWORD*)p == 0x5FF528 && (*(volatile DWORD*)(p + 0x664) & 0x80000)) ++n; }
        return n; }
    case LM_DROPS:   *cap = ImmCap(0x41F615, 10); return *(volatile int*)0x6D89A8;
    case LM_GIBS:    *cap = ImmCap(0x411992, 4);  return *(volatile int*)0x6B6A60;
    case LM_WORLD:   *cap = g_worldCapLive;       return *(volatile int*)0x68AA30;
    case LM_BODYREC: *cap = 1024; return 1024 - FreeDecalRecords();
    case LM_ARENA:   *cap = (int)(ArenaLimit() / 1024); return (int)(ArenaUsed() / 1024);
    case LM_LEVEL: {
        DWORD size = g_levelPoolMB > 0 && (DWORD)g_levelPoolMB * 0x100000 > 0x2080000 ? (DWORD)g_levelPoolMB * 0x100000 : 0x2080000;
        DWORD bottom = *(volatile DWORD*)0x676AAC, top = *(volatile DWORD*)0x676AB0;
        *cap = (int)(size / 1024);
        if (!*(volatile DWORD*)0x676AA8 || top >= size || bottom > top) return 0;
        return (int)((bottom + (size - 1 - top)) / 1024); }
    }
    *cap = 0; return 0;
}
// ---- v1.74 (user, Nov 25: "a dream would be ... not have anything disappear while in that level section"): count
// every way gore disappears early. Splats: 0x40BB00 asks 0x40B910 for a splat; with the free list [0x6968A8] empty it
// REUSES the oldest. Splat groups: 0x40B770 with the free group list [0x6968A4] empty steals a group (approx.).
// Floor / wall marks: the pool-full removal call 0x40B08E (0x40A100, ESI / EAX = the mark). Gib pieces: spawns that
// return 0 (physics pool full) and pieces that vanish before their lifetime (tracked by handle).
static volatile LONG g_lostSplats = 0, g_lostGroups = 0, g_lostMarks = 0, g_lostPieces = 0;
static DWORD g_fnSplatGet = 0x40B910, g_fnGroupGet = 0x40B770, g_fnMarkRemove = 0x40A100;
static __declspec(naked) void Hook_SplatGet()
{
    __asm {
        cmp  dword ptr ds:[0x6968A8], 0
        jne  go
        lock inc dword ptr [g_lostSplats]
    go:
        jmp  dword ptr [g_fnSplatGet]
    }
}
static __declspec(naked) void Hook_GroupGet()
{
    __asm {
        cmp  dword ptr ds:[0x6968A4], 0
        jne  go
        lock inc dword ptr [g_lostGroups]
    go:
        jmp  dword ptr [g_fnGroupGet]
    }
}
static __declspec(naked) void Hook_MarkFullRemove()
{
    __asm {
        lock inc dword ptr [g_lostMarks]
        jmp  dword ptr [g_fnMarkRemove]
    }
}
// ---- v1.75 (chaos test Nov 25: 4 min = ~480 gib pieces, the Colliding_mesh pool of 50 was full from minute 1 and
// 410 pieces were never spawned; pieces lying in view never expire). [Gore] PhysicsPieces (default 120, max 127 = the
// imm8 of the full check `cmp [0x628598], 0x32` at 0x4AD7D9 / imm 0x4AD7DF; 0 or 50 = retail).
// Pool object 0x6211E0: 50 items of 0x250, header +0x73A0 free head (0x628580), +0x73AC free count, +0x73B4 peak,
// +0x73B8 used; alloc 0x4A9AF0 / free 0x4A9B50 (no range checks inside). Extra items (our memory) are pushed onto the
// free list once the game built it; the delete dispatcher 0x4AB579 only frees items inside 0x6211E0..0x628580, so its
// type-1 branch (0x4AB579..0x4AB593) jumps to Stub_PhysFree, which also accepts our block.
static int g_physPieces = 120;
static DWORD g_physExtraLo = 0, g_physExtraHi = 0; static int g_physExtraN = 0; static bool g_physPushed = false;
static __declspec(naked) void Stub_PhysFree()
{
    __asm {
        cmp  esi, 0x6211E0
        jb   extra
        cmp  esi, 0x628580
        jb   dofree
    extra:
        cmp  esi, dword ptr [g_physExtraLo]
        jb   done
        cmp  esi, dword ptr [g_physExtraHi]
        jae  done
    dofree:
        push esi
        mov  ecx, 0x6211E0
        mov  eax, 0x4A9B50
        call eax
    done:
        push 0x4AB594
        ret
    }
}
static void PhysPoolPush()       // once, from the game thread, after the game built its free list
{
    if (g_physPushed || !g_physExtraN) return;
    __try {
        if (!*(volatile DWORD*)0x628580 && !*(volatile int*)0x628598) return;        // not built yet
        for (int i = 0; i < g_physExtraN; ++i) {
            DWORD it = g_physExtraLo + i * 0x250;
            *(volatile DWORD*)it = *(volatile DWORD*)0x628580;
            *(volatile DWORD*)0x628580 = it;
        }
        *(volatile int*)0x62858C += g_physExtraN;
        g_physPushed = true;
        Log("limits: physics pieces pool 50 -> %d (free %d, used %d)", 50 + g_physExtraN, *(volatile int*)0x62858C, *(volatile int*)0x628598);
    } __except (1) { g_physPushed = true; Log("limits: physics pieces pool - push failed"); }
}
struct PieceAge { DWORD obj, handle, born; };
static PieceAge g_pieceAges[256]; static int g_pieceAgeN = 0;
static int g_pieceGone = 0, g_pieceGoneEarly = 0; static DWORD g_pieceAgeSum = 0, g_pieceAgeMin = 0xFFFFFFFF;
static void PieceAgeTrack(DWORD obj)
{
    if (!obj) { InterlockedIncrement(&g_lostPieces); return; }
    if (g_pieceAgeN >= 256) return;
    __try { g_pieceAges[g_pieceAgeN++] = { obj, *(volatile DWORD*)(obj + 0x14), GetTickCount() }; } __except (1) {}
}
static int g_pieceRecycled = 0;
static void PieceAgeTick(DWORD now)
{
    float life = 10.0f; __try { life = *(float*)0x411BFE; } __except (1) {}
    if (g_gibStay) life = 1e9f;                                     // v1.113: no lifetime - every loss is "early"
    // v1.113: pieces that stay forever would fill the physics pool (free count [0x62858C]) and new gibs would not
    // spawn: below 12 free, the oldest tracked piece OUT OF VIEW (0x512B40 sphere test, else the oldest) is deleted the
    // way the game deletes an expired one (0x4A9230), at most 2 per frame.
    if (g_gibStay) {
        for (int rep = 0; rep < 2; ++rep) {
            int freeN = 99; __try { freeN = *(volatile int*)0x62858C; } __except (1) {}
            if (freeN >= 12 || g_pieceAgeN == 0) break;
            int pick = -1, pickSeen = -1;
            for (int i = 0; i < g_pieceAgeN; ++i) {
                PieceAge& a = g_pieceAges[i]; bool out = true;
                __try { if (((DWORD (__cdecl*)(DWORD))0x4A8D20)(a.handle) != a.obj) continue;
                        if (*(volatile DWORD*)(a.obj + 0x84) & 2) continue;                 // already being deleted
                        out = ((bool (__cdecl*)(float*, float))0x512B40)((float*)(a.obj + 0x1C), 0.5f); } __except (1) { continue; }
                if (out) { if (pick < 0 || a.born < g_pieceAges[pick].born) pick = i; }
                else if (pickSeen < 0 || a.born < g_pieceAges[pickSeen].born) pickSeen = i;
            }
            if (pick < 0) pick = pickSeen;
            if (pick < 0) break;
            __try { ((void (__cdecl*)(DWORD))0x4A9230)(g_pieceAges[pick].obj); } __except (1) {}
            if (g_pieceRecycled++ < 10) Log("gore: physics pool nearly full (%d free) - oldest %s gib piece removed (age %u s)", freeN,
                pick == pickSeen ? "visible" : "unseen", (now - g_pieceAges[pick].born) / 1000);
            g_pieceAges[pick] = g_pieceAges[--g_pieceAgeN];
        }
    }
    for (int i = 0; i < g_pieceAgeN; ) {
        PieceAge& a = g_pieceAges[i]; bool gone = false;
        __try { gone = ((DWORD (__cdecl*)(DWORD))0x4A8D20)(a.handle) != a.obj; } __except (1) { gone = true; }
        if (gone) {
            DWORD age = now - a.born; ++g_pieceGone; g_pieceAgeSum += age; if (age < g_pieceAgeMin) g_pieceAgeMin = age;
            if (age + 2000 < (DWORD)(life * 1000)) ++g_pieceGoneEarly;
            g_pieceAges[i] = g_pieceAges[--g_pieceAgeN]; continue;
        }
        ++i;
    }
}
static void LimitSummary(const char* why)
{
    if (!g_limSince || GetTickCount() - g_limSince < 60000) return;      // loading screens / cutscenes: nothing to say
    char line[1800]; int o = _snprintf(line, sizeof(line), "LIMITS (%s, %u min): highest/limit (now) - ", why, (GetTickCount() - g_limSince) / 60000);
    for (int i = 0; i < LM_N && o > 0 && o < (int)sizeof(line) - 80; ++i) {
        const LimitStat& s = g_lim[i];
        if (g_limCap[i] > 0) o += _snprintf(line + o, sizeof(line) - o, "%s%s %d/%d (now %d)", i ? ", " : "", s.name, s.peak, g_limCap[i], s.now);
        else o += _snprintf(line + o, sizeof(line) - o, "%s%s %d (now %d)", i ? ", " : "", s.name, s.peak, s.now);
        if (s.full) o += _snprintf(line + o, sizeof(line) - o, " (FULL x%d)", s.full);
    }
    Log("%s", line);
    Log("GORE LOST (%s): blood splats reused %ld, splat groups full %ld, floor / wall marks removed (pool full) %ld, "
        "gib pieces not spawned (physics pool full) %ld, gib pieces gone %d (%d before their lifetime; average age %.1f s, "
        "youngest %.1f s)", why, g_lostSplats, g_lostGroups, g_lostMarks, g_lostPieces, g_pieceGone, g_pieceGoneEarly,
        g_pieceGone ? g_pieceAgeSum / 1000.0 / g_pieceGone : 0.0, g_pieceGone ? g_pieceAgeMin / 1000.0 : 0.0);
}
static void LimitReset()
{
    for (auto& s : g_lim) { s.peak = 0; s.full = 0; s.lastFull = 0; }
    g_lostSplats = g_lostGroups = g_lostMarks = g_lostPieces = 0;                 // v1.74
    g_pieceGone = g_pieceGoneEarly = 0; g_pieceAgeSum = 0; g_pieceAgeMin = 0xFFFFFFFF; g_pieceAgeN = 0;
    g_limSince = g_limLastSum = GetTickCount();
}
static void LimitMonitorTick()
{
    if (!g_limitMon) return;
    DWORD now = GetTickCount();
    if (now - g_limLastTick < 1000) return;
    g_limLastTick = now;
    // levels: the "level running" flag [0x759BDC] bit 0 and the player entity [0x6B70FC] (new = restart / next level).
    // Each level gets its own summary; menus are not counted.
    static bool wasRunning = false; static DWORD wasPlayer = 0;
    bool running = false; DWORD player = 0;
    __try { running = (*(volatile BYTE*)0x759BDC & 1) != 0; player = *(volatile DWORD*)0x6B70FC; } __except (1) {}
    if (running && player) {
        if (!wasRunning || player != wasPlayer) {
            if (wasRunning) LimitSummary("level restarted");
            LimitReset();
        }
    } else {
        if (wasRunning) LimitSummary("level ended");
        g_limSince = 0;
    }
    wasRunning = running && player; wasPlayer = player;
    if (!g_limSince) return;
    __try {
        for (int i = 0; i < LM_N; ++i) {
            int cap = 0, u = LimitUsed(i, &cap);
            g_limCap[i] = cap;
            LimitStat& s = g_lim[i];
            s.now = u;
            if (u > s.peak) s.peak = u;
            bool full = i == LM_NORAG ? u > 0 : (i == LM_LEVEL ? cap > 0 && u * 100 >= cap * 95 : cap > 0 && u >= cap);
            if (full && now - s.lastFull > 10000) {
                ++s.full; s.lastFull = now;
                if (i == LM_NORAG) Log("LIMIT: %d dead bod%s got no ragdoll (slots busy, 2 started that frame, or the game refused it - far / off-screen bodies)", u, u == 1 ? "y" : "ies");
                else Log("LIMIT FULL: %s %d of %d", s.name, u, cap);
            }
        }
    } __except (1) {}
    // v1.113: PieceAgeTick runs every frame from GibBloodTick (pool room for the staying gib pieces)
    if (now - g_limLastSum > (DWORD)g_limitMin * 60000) { g_limLastSum = now; LimitSummary("timed"); }
}
static __declspec(naked) void Stub_WorldInit()   // replaces "mov eax, 0x1106000" (array start) in 0x40A200
{
    __asm {
        pushad
        call WorldInit
        popad
        mov  eax, dword ptr [g_worldArr]
        ret
    }
}
// (6) LEAK FIX: every body decal makes a D3D vertex buffer (device->CreateVertexBuffer at 0x52F8CE, stored in
//     record +8) and NO code ever releases it - a reused record just overwrites the pointer. Release the old
//     buffer when a record is reused (the record sat on the free list, nothing draws it).
static void __cdecl ReleaseOldDecalVB(DWORD rec)
{
    __try {
        DWORD vb = *(DWORD*)(rec + 8);   // COM object: vtable slot 2 = Release (stdcall, this)
        if (vb) { *(DWORD*)(rec + 8) = 0; ((ULONG (__stdcall*)(DWORD))(*(DWORD**)vb)[2])(vb); ++g_vbReleased; }
    } __except (1) {}
}
static __declspec(naked) void Stub_DecalVB()   // replaces "mov eax,[0x913C48]" at 0x52F8C5 (ebx = record)
{
    __asm {
        pushad
        push ebx
        call ReleaseOldDecalVB
        add  esp, 4
        popad
        mov  eax, dword ptr ds:[0x913C48]
        ret
    }
}
// v0.50: the gun-interrogation camera from the old exe patch, now done at run time (no patched pun.exe needed).
// Camera table 0x667418..0x6675EC, 0x24-byte entries (key, pos xyz, dir xyz, float, probe); slot 1 of key 1 (gun)
// at 0x667484 becomes "E2" (over the shoulder), and the pick at 0x4D8C08 becomes random between the gun cameras
// (if the picked camera is blocked the game still falls back to the other one).
static const BYTE kCamE2[36] = { 0x01,0x00,0x00,0x00, 0x00,0x00,0x80,0xbe, 0xcd,0xcc,0xec,0x3f, 0x00,0x00,0x40,0xbf,
    0x9c,0x9c,0x97,0xbe, 0x9c,0x9c,0x97,0xbe, 0xac,0x78,0x68,0x3f, 0x00,0x00,0x80,0x3f, 0x00,0x00,0x40,0x3f };
static const BYTE kCamRetail[36] = { 0x01,0x00,0x00,0x00, 0x37,0x89,0x81,0x3e, 0x02,0x2b,0x07,0x40, 0x58,0x39,0x14,0xbf,
    0x85,0xeb,0x11,0xbf, 0x9e,0xef,0x07,0xbf, 0x12,0x83,0x20,0x3f, 0x00,0x00,0x80,0x3f, 0x00,0x00,0x40,0x3f };
// v0.54: the Oct 2004 gun camera = entry 3 of the same table in the Oct 2004 PS2 demo (SLUS_291.38 + OPM 90 disc);
// every later build (Jan 2005 beta, Xbox, PS2 / PC retail) has kCamRetail. Above / behind the LEFT shoulder, 42 deg down.
static const BYTE kCamOct2004[36] = { 0x01,0x00,0x00,0x00, 0x9c,0xc4,0x20,0xbe, 0x19,0x04,0x16,0x40, 0x68,0x91,0xed,0xbe,
    0x8b,0x6c,0x67,0xbe, 0x1f,0x85,0x2b,0xbf, 0x7d,0x3f,0x35,0x3f, 0x00,0x00,0x80,0x3f, 0x00,0x00,0x40,0x3f };
// [Settings] GunInterrogationCamera: 0 = retail, 1 = over-the-shoulder (E2) + front at random, 2 = Oct 2004 + front at
// random, 3 = Oct 2004 only (the front camera only if the first one is blocked). Menu: Camera & Photo page.
static int g_gunCam = 1;
static int g_gunCamApplied = -1;
static const char* kGunCamNames[4] = { "Retail", "Over the shoulder + front", "Beta + front", "Beta only" };   // v1.08: "Oct 2004" -> "Beta" (user)
static void GunCamApply()      // writes gun camera 1 for the current setting (cheap: only when it changed)
{
    if (g_gunCam == g_gunCamApplied) return;
    const BYTE* src = g_gunCam == 1 ? kCamE2 : (g_gunCam >= 2 ? kCamOct2004 : kCamRetail);
    DWORD old; VirtualProtect((void*)0x667484, 36, PAGE_READWRITE, &old);
    memcpy((void*)0x667484, src, 36);
    VirtualProtect((void*)0x667484, 36, old, &old);
    g_gunCamApplied = g_gunCam;
    Log("gun interrogation camera: %s", kGunCamNames[g_gunCam & 3]);
}
static int __cdecl CamPickC(int count)   // returns the game's loop start (0 = first camera, -n = camera n)
{
    GunCamApply();                        // menu changes take effect at the next interrogation
    if ((g_gunCam != 1 && g_gunCam != 2) || count <= 0) return 0;
    return -(rand() % count);
}
static __declspec(naked) void Stub_CamPick()   // replaces "xor edx,edx / xor eax,eax / mov ecx,0x667418" (esi = key, ecx = count)
{
    __asm {
        xor  edx, edx
        cmp  esi, 1               // gun interrogation cameras only
        jne  done
        push ecx
        push ecx
        call CamPickC
        add  esp, 4
        pop  ecx
        mov  edx, eax             // the game's loop counts edx up to 0 = picks that entry
    done:
        xor  eax, eax
        mov  ecx, 0x667418
        ret
    }
}
static void InstallGunCamera()
{
    char ini[MAX_PATH]; snprintf(ini, sizeof(ini), "%s\\ExtendedCut.ini", g_dir);
    g_gunCam = GetPrivateProfileIntA("Settings", "GunInterrogationCamera", 1, ini);
    if (g_gunCam < 0 || g_gunCam > 3) g_gunCam = 1;
    g_envCams = GetPrivateProfileIntA("Settings", "CustomInterrogationCameras", 1, ini) ? 1 : 0;   // v1.127
    bool tableOk = !memcmp((void*)0x667484, kCamRetail, 36) || !memcmp((void*)0x667484, kCamE2, 36);
    bool siteOk = !memcmp((void*)0x4D8C08, "\x33\xD2\x33\xC0\xB9\x18\x74\x66\x00", 9);
    // the old patched exe ("call 0x5F4C00" + 4 nops, its random pick in a code cave) - same 9 bytes, so take it over
    bool oldExe = *(BYTE*)0x4D8C08 == 0xE8 && *(DWORD*)0x4D8C09 == 0x5F4C00 - (0x4D8C08 + 5);
    if (oldExe) Log("gun interrogation camera: old exe patch found - replaced by the menu choice");
    if (!tableOk || !(siteOk || oldExe)) { Log("gun interrogation camera: game code not as expected - unchanged"); return; }
    PatchJmpOrCall(0x4D8C08, 0xE8, (void*)Stub_CamPick, 9);
    GunCamApply();
}
// v0.50.1 (bug hunt B1): the floor / wall decal add path 0x40A4E0 zeroes the record's vertex buffer at 0x40A500
// without Release -> one leaked buffer per reused slot. Release it first (0x40A460 zeroes +0xC4 after its own
// Release, so nothing is released twice). ebp = the record at 0x40A4F2 ("lea ebx,[ebp+0xC4]").
static int g_worldVbReleased = 0;
static void __cdecl ReleaseOldWorldVB(DWORD rec)
{
    __try {
        DWORD vb = *(DWORD*)(rec + 0xC4);
        if (vb) { *(DWORD*)(rec + 0xC4) = 0; ((ULONG (__stdcall*)(DWORD))(*(DWORD**)vb)[2])(vb); ++g_worldVbReleased; }
    } __except (1) {}
}
static __declspec(naked) void Stub_WorldVB()
{
    __asm {
        pushad
        push ebp
        call ReleaseOldWorldVB
        add  esp, 4
        popad
        lea  ebx, [ebp + 0xC4]
        ret
    }
}
static void InstallGoreLimits()
{
    // v0.50.4: the byte check here was damaged in v0.50.1-3 (so the fix never switched on). Now behind
    // [Settings] WorldDecalLeakFix, default 0 until it has been tested in game.
    char iniL[MAX_PATH]; snprintf(iniL, sizeof(iniL), "%s\\ExtendedCut.ini", g_dir);
    if (!GetPrivateProfileIntA("Settings", "WorldDecalLeakFix", 0, iniL))
        Log("limits: floor / wall decal buffer leak fix off (WorldDecalLeakFix=0)");
    else if (!memcmp((void*)0x40A4F2, "\x8D\x9D\xC4\x00\x00\x00", 6)) {   // lea ebx,[ebp+0xC4]
        PatchJmpOrCall(0x40A4F2, 0xE8, (void*)Stub_WorldVB, 6);
        Log("limits: floor / wall decal graphics-buffer leak fix on");
    } else Log("limits: floor / wall decal buffer site not as expected - leak fix off");
    if (!memcmp((void*)0x52F8C5, "\xA1\x48\x3C\x91\x00", 5) && !memcmp((void*)0x52F8BB, "\x89\x0B", 2)) {
        PatchJmpOrCall(0x52F8C5, 0xE8, (void*)Stub_DecalVB, 5);
        Log("limits: body decal graphics-buffer leak fix on (old buffer released when a decal slot is reused)");
    } else Log("limits: decal buffer site not as expected - leak fix off");
    // (1) body decal records
    BYTE* rec = (BYTE*)VirtualAlloc(nullptr, kBodyRecords * 0x20, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (rec && *(BYTE*)0x52EA72 == 0xB8 && *(BYTE*)0x52EB08 == 0x3D &&
        PatchImm32(0x52EA73, 0xC91610, (DWORD)rec, "body decal records start")) {
        PatchImm32(0x52EB09, 0xC93610, (DWORD)rec + kBodyRecords * 0x20, "body decal records end");
        Log("limits: body decal records 256 -> %d", kBodyRecords);
    }
    // (2) arena: bigger (only if not allocated yet) + reset on every record rebuild
    if (*(volatile DWORD*)0xC93634 == 0 && *(BYTE*)0x52EA40 == 0x68 && *(BYTE*)0x52EA24 == 0x3D) {
        DWORD cur = *(DWORD*)0x52EA41;
        if (cur == *(DWORD*)0x52EA25 && cur >= 0x19000 && cur < kArenaBytes &&
            PatchImm32(0x52EA41, cur, kArenaBytes, "decal arena size")) {
            PatchImm32(0x52EA25, cur, kArenaBytes, "decal arena limit");
            Log("limits: body decal memory %u KB -> %u KB", cur / 1024, kArenaBytes / 1024);
        }
    } else Log("limits: decal arena already allocated (%08X) - size unchanged", *(volatile DWORD*)0xC93634);
    if (*(BYTE*)0x530911 == 0xE9 && 0x530911 + 5 + *(LONG*)0x530912 == 0x52EA60) {
        PatchJmpOrCall(0x530911, 0xE9, (void*)Stub_ArenaReset, 5);
        Log("limits: body decal memory is now cleared at every level load");
    } else Log("limits: level-load decal reset site not as expected - skipped");
    // (3) gib bursts per moment
    PatchByte(0x411992, 4, 16, "gib cap (head)");
    PatchByte(0x4119F1, 4, 16, "gib cap (limb)");
    PatchByte(0x411B37, 4, 16, "gib cap (piece)");
    Log("limits: gib bursts / pieces per moment 4 -> 16");
    // (4) world decals
    // v0.50: works on the retail exe too (caps 20 / 17 = 0x14 / 0x11) - the 125-decal exe (.decals section) is no
    // longer needed: the pool lives in plugin memory either way.
    static const BYTE capFull[6] = { 0x83, 0x3D, 0x30, 0xAA, 0x68, 0x00 };
    static const BYTE headLd[6] = { 0x8B, 0x1D, 0x38, 0xAA, 0x68, 0x00 }, fade[6] = { 0x8B, 0x15, 0x38, 0xAA, 0x68, 0x00 };
    BYTE cf = *(BYTE*)0x40B07E, cn = *(BYTE*)0x40B099;
    bool capsKnown = (cf == 0x7D && cn == 0x7A) || (cf == 0x14 && cn == 0x11);
    g_worldArr = (BYTE*)VirtualAlloc(nullptr, 600 * 0xD8, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (g_worldArr && capsKnown && !memcmp((void*)0x40B078, capFull, 6) && !memcmp((void*)0x40B093, capFull, 6) &&
        !memcmp((void*)0x40B082, headLd, 6) && !memcmp((void*)0x40A1B0, fade, 6) &&
        *(BYTE*)0x40A226 == 0xB8 && *(BYTE*)0x40A375 == 0x3D) {
        PatchJmpOrCall(0x40A226, 0xE8, (void*)Stub_WorldInit, 5);
        PatchJmpOrCall(0x40B078, 0xE8, (void*)Stub_WorldCapFull, 7);
        PatchJmpOrCall(0x40B093, 0xE8, (void*)Stub_WorldCapNear, 7);
        PatchJmpOrCall(0x40B082, 0xE8, (void*)Stub_WorldPickRemove, 6);
        PatchJmpOrCall(0x40A1B0, 0xE9, (void*)WorldFadeOne, 5);
        Log("limits: floor / wall decals: pool %d at the next level load, keep-blood rule on", kWorldCaps[g_goreWorld]);
    } else Log("limits: floor / wall decal code not as expected - unchanged");
    // v1.73 (user, Nov 24: "blood and gibs disappear pretty quickly now"): the blood DROP splats (0x41F5C0 drops ->
    // 0x40BB00) have their own pool of 400 (static array 0x6971B8..0x6A07B8, 0x60 each, built by 0x40B580 at every
    // level start; when full the oldest splat is reused, 0x40B910). Our head-pop splatter, bleeding pieces and stump
    // spurts make ~150 drops per head pop -> 2-3 head pops recycled the older blood. [Gore] SplatPool (default 2000,
    // 0 = retail 400): our own array; only the init's start (0x40B598) and end (0x40B698) know the array.
    {   char ini[MAX_PATH]; snprintf(ini, sizeof(ini), "%s\\ExtendedCut.ini", g_dir);
        int n = (int)GetPrivateProfileIntA("Gore", "SplatPool", 2000, ini); n = n / 5 * 5;
        if (n > 400 && n <= 10000 && *(BYTE*)0x40B597 == 0xB8 && *(BYTE*)0x40B697 == 0x3D) {
            BYTE* arr = (BYTE*)VirtualAlloc(nullptr, (SIZE_T)n * 0x60, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            if (arr && PatchImm32(0x40B598, 0x006971B8, (DWORD)arr, "splat pool start") &&
                PatchImm32(0x40B698, 0x006A07B8, (DWORD)(arr + n * 0x60), "splat pool end"))
                Log("limits: blood drop splats 400 -> %d (from the next level load)", n);
            else Log("limits: blood drop splat pool not changed");
        } else Log("limits: blood drop splats 400 (SplatPool=%d)", n);
        if (GetPrivateProfileIntA("Display", "AlphaBackBuffer", 1, ini) && *(BYTE*)0x511DCC == 0xA3 && *(DWORD*)0x511DCD == 0x913C58) {
            PsCall(0x511DCC, (void*)Stub_BackBufferFormat);           // v1.81 test
            // full screen: "Resolution Bit Depth" 16 (registry HKCU\Software\THQ\The Punisher - the launcher's default on
            // this PC) -> R5G6B5 (0x511E47) and the 16-bit B&W shader slaughter_mode_16 (0x514E40) = no colour kept at all.
            // jne at 0x511E45 -> jmp: always A8R8G8B8.
            if (*(BYTE*)0x511E45 == 0x75) { static const BYTE j = 0xEB; PsWrite(0x511E45, &j, 1); }
            Log("display: back buffer with alpha (A8R8G8B8, also when the game is set to 16-bit) - B&W keeps colour where the frame says so");
        }
    }
    PsInstallButton();                                                 // v1.82 (does nothing while the toggle is off)
    // v0.50: physical gib pieces last 60 s instead of 10 (the old exe patch; longer crashes at 0x5792F3)
    {   // v0.50.1: option, default 10 s = retail (60 s pieces are linked to the zoo crash at 0x5792F3)
        char ini[MAX_PATH]; snprintf(ini, sizeof(ini), "%s\\ExtendedCut.ini", g_dir);
        int sec = GetPrivateProfileIntA("Gore", "GibPieceSeconds", 30, ini);   // v1.73: default 30 (user: gibs vanish fast)
        if (sec > 60) sec = 60;
        float f = (float)sec; DWORD v; memcpy(&v, &f, 4);
        if (sec > 10 && *(DWORD*)0x411BFE == 0x41200000) PatchImm32(0x411BFE, 0x41200000, v, "gib piece lifetime");
        Log("limits: gib pieces last %.0f s (GibPieceSeconds=%d)", *(float*)0x411BFE, sec);
        g_gibStay = GetPrivateProfileIntA("Gore", "GibPiecesStay", 1, ini) ? 1 : 0;          // v1.113
        if (g_gibStay) Log("limits: gib pieces stay for the whole level (GibPiecesStay=1; the oldest unseen one makes room when the physics pool is full)");
    }
    DestroyLogInstall();                                               // v1.113 rig diagnostic
    // (5) per-kill wound marks
    if (!memcmp((void*)0x4CDA33, "\xA1\x30\x11\x7D\x00", 5)) {
        PatchJmpOrCall(0x4CDA33, 0xE8, (void*)Stub_QkDecal, 5);
        Log("gore: per-kill wound marks hooked at 004CDA33");
    } else Log("gore: quick-kill decal start not as expected - per-kill wound marks off");
}

// the 11-byte decision patch: call stub / test al,al / jne apply (same place as the retail jne) / jmp skip
static bool PatchGibDecision(DWORD at, void* stub, BYTE skipRel, const char* name)
{
    BYTE* p = (BYTE*)at;
    static const BYTE head[7] = { 0xA1, 0x2C, 0x11, 0x7D, 0x00, 0x85, 0xC0 };
    if (memcmp(p, head, 7) != 0 || !(p[7] == 0x75 || p[7] == 0xEB) || p[8] != 0x29 || p[9] != 0xA1 || p[10] != 0xFC) {
        Log("gore: %s head-gib check at %08X not as expected (%02X %02X %02X %02X %02X %02X %02X %02X %02X) - Exploding heads not installed there",
            name, at, p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7], p[8]);
        return false;
    }
    BYTE was = p[7];
    DWORD old; VirtualProtect(p, 11, PAGE_EXECUTE_READWRITE, &old);
    p[0] = 0xE8; *(LONG*)(p + 1) = (LONG)((DWORD)stub - (at + 5));
    p[5] = 0x84; p[6] = 0xC0;          // test al, al
    p[7] = 0x75; p[8] = 0x29;          // jne apply (the retail target)
    p[9] = 0xEB; p[10] = skipRel;      // jmp skip (the retail "cancel" target)
    VirtualProtect(p, 11, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 11);
    Log("gore: %s head-gib decision hooked at %08X (exe had %s = %s)", name, at, was == 0xEB ? "EB 29" : "75 29",
        was == 0xEB ? "head-gib unlock, gore-patched" : "retail check");
    return true;
}
// v0.77: GIB STUMPS - Original / Restored / Random variation ([Gore] Stumps 0 / 1 / 2, Gore page).
// The game's own stump models ship pointing INWARD (only a flat cone shows); flipped outward with their own textures
// they show torn meat + bone (the neck matches the store-kiosk attract video). tools\5 Cut hunt\stumps_restored.py
// ADDS variant files to mini.vpp next to the untouched originals: <stub>_u (restored), <stub>_b (restored, bloodier
// texture), hips also <stub>_s (slim, for thin bodies). The game loads a gib's stump by the name in the enemy CLASS
// record (+0x150 = 5 x 24-byte names, base 0x6B7258 + class * 0x2D0, slot order neck / l arm / r arm / l leg / r leg)
// inside the gib function 0x411870 (esi = corpse, 1st arg = gib type, slot = 0x6B70DC[type], class = corpse +0x248).
// An entry hook on 0x411870 writes the chosen file name there just before. Without the variant files in mini.vpp the
// option stays on Original (a missing file would break the gib).
static int   g_goreStumps = 1;
static bool  g_stumpFiles = false;
static bool  g_stumpTucked = false;   // v0.78: arms <stub>_t (tucked) in the Random pool
static bool  g_stumpCone = false;     // v0.79: legs <stub>_c (cone + piece v2) in the Random pool
static void* g_trGibEntry = nullptr;
static int   g_stumpLogs = 0;
static const char* const kStubBase[5] = { "stub-neck", "stub-l_shldr", "stub-r_shoulder", "stub-l_hip", "stub-r_hip" };
static void* EntryHook(DWORD at, int len, const BYTE* expect, void* hook, const char* what);
static void __cdecl StumpPick(DWORD corpse, int type)
{
    __try {
        if (type < 0 || type > 7) return;
        int slot = *(volatile int*)(0x6B70DC + type * 4);
        if (slot < 0 || slot > 4) return;
        int cls = *(volatile int*)(corpse + 0x248);
        if (cls < 0 || cls > 400) return;
        char* nm = (char*)(0x6B7258 + cls * 0x2D0 + slot * 24);
        if (strncmp(nm, kStubBase[slot], strlen(kStubBase[slot])) != 0) return;     // not a name we know - leave it
        int mode = g_stumpFiles ? g_goreStumps : 0;
        const char* suf = "";
        if (mode == 1) suf = "_u";
        else if (mode == 2) {                       // the restored one is part of the random pool
            static const char* hip[4] = { "_u", "_b", "_s", "_c" }, *neck[2] = { "_u", "_b" }, *arm[3] = { "_u", "_b", "_t" };
            if (slot >= 3) suf = hip[rand() % (g_stumpCone ? 4 : 3)];
            else if (slot >= 1) suf = arm[rand() % (g_stumpTucked ? 3 : 2)];
            else suf = neck[rand() % 2];
        }
        char want[24];
        snprintf(want, sizeof(want), "%s%s.rfm", kStubBase[slot], suf);
        if (strcmp(nm, want) != 0) memcpy(nm, want, strlen(want) + 1);
        if (g_stumpLogs < 12) { ++g_stumpLogs; Log("gore: gib slot %d (class %d) -> %s", slot, cls, want); }
    } __except (1) {}
}
static __declspec(naked) void EH_GibEntry()
{
    __asm {
        pushad
        mov  eax, [esp + 36]          // 1st argument = gib type (after the 8 pushad registers + return address)
        push eax
        push esi                      // the corpse
        call StumpPick
        add  esp, 8
        popad
        jmp  dword ptr [g_trGibEntry]
    }
}
static void InstallStumps(const char* ini)
{
    g_goreStumps = (int)GetPrivateProfileIntA("Gore", "Stumps", 1, ini);
    if (g_goreStumps < 0) g_goreStumps = 0; if (g_goreStumps > 2) g_goreStumps = 2;
    char exe[MAX_PATH]; GetModuleFileNameA(NULL, exe, MAX_PATH); if (char* q = strrchr(exe, '\\')) *q = 0;
    char mv[MAX_PATH]; snprintf(mv, MAX_PATH, "%s\\dvd_pc\\data\\mini.vpp", exe);
    g_stumpFiles = false;
    if (FILE* f = fopen(mv, "rb")) {                                  // the directory is at the start of the archive
        static char buf[0x10000]; size_t n = fread(buf, 1, sizeof(buf), f); fclose(f);
        int found = 0;
        for (const char* want : { "stub-neck_u.rxm", "stub-l_hip_b.rxm", "stub-r_hip_s.rxm", "stub-r_shoulder_b.rxm" })
            for (size_t i = 0; i + strlen(want) <= n; ++i) if (!_strnicmp(buf + i, want, strlen(want))) { ++found; break; }
        g_stumpFiles = found == 4;
        for (const char* want : { "stub-l_shldr_t.rxm" })
            for (size_t i = 0; i + strlen(want) <= n; ++i) if (!_strnicmp(buf + i, want, strlen(want))) { g_stumpTucked = true; break; }
        for (const char* want : { "stub-l_hip_c.rxm" })
            for (size_t i = 0; i + strlen(want) <= n; ++i) if (!_strnicmp(buf + i, want, strlen(want))) { g_stumpCone = true; break; }
        if (!g_stumpFiles) g_stumpTucked = g_stumpCone = false;
    }
    static const BYTE want[5] = { 0x83, 0xEC, 0x58, 0x53, 0x55 };     // sub esp,58h / push ebx / push ebp
    g_trGibEntry = EntryHook(0x411870, 5, want, (void*)EH_GibEntry, "gib stumps");
    static const char* nm[3] = { "Original", "Restored", "Random variation" };
    Log("gore: gib stumps %s%s%s%s", nm[g_goreStumps], g_stumpFiles ? "" : " - the restored stump files are not in mini.vpp, Original is used",
        g_stumpTucked ? " (random pool has the tucked arms)" : "", g_stumpCone ? " (and the cone + piece legs)" : "");
}
static void InstallGore(const char* ini)
{
    InstallStumps(ini);   // v0.77
    g_goreHeads   = (int)GetPrivateProfileIntA("Gore", "ExplodingHeads", 2, ini);
    g_goreClothes = GetPrivateProfileIntA("Gore", "BloodOnClothes", 0, ini) ? 1 : 0;
    g_goreBullet  = (int)GetPrivateProfileIntA("Gore", "BulletHitBlood", 0, ini);
    g_goreVary    = GetPrivateProfileIntA("Gore", "WoundVariation", 1, ini) ? 1 : 0;
    g_goreKillWounds = GetPrivateProfileIntA("Gore", "KillWounds", 1, ini) ? 1 : 0;           // v0.46
    g_goreGunHeads = (int)GetPrivateProfileIntA("Gore", "GunfireHeads", 0, ini);              // v0.48.1
    if (g_goreGunHeads < 0) g_goreGunHeads = 0; if (g_goreGunHeads > 3) g_goreGunHeads = 3;
    g_goreCritPct = (int)GetPrivateProfileIntA("Gore", "CritChance", 25, ini);                // v0.50.8
    g_gunPool = GetPrivateProfileIntA("Gore", "GunInterrogationPool", 1, ini) ? 1 : 0;        // v1.63
    g_headChunks = (int)GetPrivateProfileIntA("Gore", "HeadGibChunks", 3, ini);                 // v1.63
    g_envGibBox = GetPrivateProfileIntA("Gore", "EnvKillGibBox", 1, ini) ? 1 : 0;               // v1.99c
    if (g_headChunks < 0) g_headChunks = 0; if (g_headChunks > 4) g_headChunks = 4;
    PatchCall(0x411C4D, (void*)Hook_GibPiece, 0x4AE090);                                       // v1.63: extra head gib chunks
    g_headSplatter = GetPrivateProfileIntA("Gore", "HeadPopSplatter", 1, ini) ? 1 : 0;        // v1.66
    g_stumpBleed = GetPrivateProfileIntA("Gore", "StumpBleed", 1, ini) ? 1 : 0;               // v1.70
    { char nd[32]; GetPrivateProfileStringA("Developer", "NooseDripDown", "0.05", nd, sizeof(nd), ini); g_nooseDripDown = (float)atof(nd);
      if (g_nooseDripDown < -3.0f) g_nooseDripDown = -3.0f; if (g_nooseDripDown > 1.0f) g_nooseDripDown = 1.0f; }   // v1.137
    g_nooseAnimLog = GetPrivateProfileIntA("Developer", "NooseAnimLog", 0, ini) ? 1 : 0;      // v1.147: off (test done)
    g_deathVariety = GetPrivateProfileIntA("Gore", "DeathVariety", 0, ini) ? 1 : 0;
#ifdef EC_RELEASE
    g_deathVariety = 0;   // release 0.4.0: not in this release
#endif           // v1.76
    g_dvPoseShare = (int)GetPrivateProfileIntA("Gore", "DeathPoseShare", 45, ini);            // v1.113
    g_ragFixes = GetPrivateProfileIntA("Gore", "RagdollFixes", 1, ini) ? 1 : 0;               // v1.76
    if (g_ragFixes) {
        PatchByte(0x55201A, 0x01, 0x7F, "ragdolls per frame");
        if (*(BYTE*)0x552F91 == 0xD8 && *(BYTE*)0x552F92 == 0x1D) PatchImm32(0x552F93, 0x005F5300, (DWORD)&g_ragSettle, "ragdoll settle time");
        Log("ragdoll: no per-frame start limit, late slot for bodies that missed one, settle after %.0f s", g_ragSettle);
    }
    g_pieceBlood = GetPrivateProfileIntA("Gore", "GibPieceBlood", 1, ini) ? 1 : 0;            // v1.66
    PatchCall(0x411D2C, (void*)Hook_HeadDrops, 0x41F5C0);                                      // v1.66: head pop drops
    PatchCall(0x40BBA0, (void*)Hook_SplatGet, 0x40B910);                                       // v1.74: count reused splats
    PatchCall(0x40BB8D, (void*)Hook_GroupGet, 0x40B770);                                       // v1.74: count full splat groups
    PatchCall(0x40B08E, (void*)Hook_MarkFullRemove, 0x40A100);                                 // v1.74: count removed floor marks
    {   // v1.75: physics pieces pool
        g_physPieces = (int)GetPrivateProfileIntA("Gore", "PhysicsPieces", 120, ini);
        if (g_physPieces > 127) g_physPieces = 127;
        if (g_physPieces > 50 && *(BYTE*)0x4AD7DF == 0x32 && !memcmp((void*)0x4AB579, "\x81\xFE\xE0\x11\x62\x00", 6)) {
            g_physExtraN = g_physPieces - 50;
            BYTE* blk = (BYTE*)VirtualAlloc(nullptr, (SIZE_T)g_physExtraN * 0x250, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            if (blk) {
                g_physExtraLo = (DWORD)blk; g_physExtraHi = (DWORD)blk + g_physExtraN * 0x250;
                PatchJmpOrCall(0x4AB579, 0xE9, (void*)Stub_PhysFree, 0x1B);
                PatchByte(0x4AD7DF, 0x32, (BYTE)g_physPieces, "physics pieces cap");
                Log("limits: physics pieces pool -> %d at the first level (extra block %08X)", g_physPieces, g_physExtraLo);
            } else g_physExtraN = 0;
        } else Log("limits: physics pieces pool 50 (PhysicsPieces=%d)", g_physPieces);
    }
    {   // v1.68: the physics minimum sizes in 0x4B5E30 -> our floats (the game's values except while a gib piece spawns)
        static const DWORD box[] = { 0x4B625A, 0x4B626F, 0x4B6288, 0x4B638E, 0x4B63A7, 0x4B63C0 }, ball[] = { 0x4B6336, 0x4B640E, 0x4B64B4 };
        int ok = 0;
        for (DWORD a : box)  if (*(BYTE*)a == 0xD8 && *(BYTE*)(a + 1) == 0x1D && PatchImm32(a + 2, 0x005F56B8, (DWORD)&g_physBoxMin, "gib box min")) ++ok;
        for (DWORD a : ball) if (*(BYTE*)a == 0xD8 && *(BYTE*)(a + 1) == 0x1D && PatchImm32(a + 2, 0x005F532C, (DWORD)&g_physBallMin, "gib ball min")) ++ok;
        Log("gore: gib pieces %s (%d of 9 physics size checks redirected)", ok == 9 ? "lie on the ground (their real size, retail: a 30 cm box)" : "as in retail", ok);
    }
    Log("gore: head pop blood %s, gib pieces bleed %s", g_headSplatter ? "Splatter" : "Original (drops on the neck)", g_pieceBlood ? "on" : "off");
    Log("gore: %d extra chunk(s) per head gib (HeadGibChunks)", g_headChunks);
    {   char kn[32]; GetPrivateProfileStringA("Developer", "PoolTestKey", "", kn, sizeof(kn), ini);
        for (char* c = kn; *c; ++c) if (*c == ';' || *c == ' ') { *c = 0; break; }
        Target tk = ParseTarget(kn); g_poolTestVk = kn[0] && tk.kind == T_KEY ? tk.value : 0;
        GetPrivateProfileStringA("Developer", "KillTestKey", "", kn, sizeof(kn), ini);          // v1.76
        for (char* c = kn; *c; ++c) if (*c == ';' || *c == ' ') { *c = 0; break; }
        Target kt = ParseTarget(kn); g_killTestVk = kn[0] && kt.kind == T_KEY ? kt.value : 0;
        GetPrivateProfileStringA("Developer", "LoadPositionKey", "", kn, sizeof(kn), ini);
        for (char* c = kn; *c; ++c) if (*c == ';' || *c == ' ') { *c = 0; break; }
        Target lt = ParseTarget(kn); g_loadPosVk = kn[0] && lt.kind == T_KEY ? lt.value : 0;
        GetPrivateProfileStringA("Developer", "InterrogationPushKey", "", kn, sizeof(kn), ini);   // v1.99c rig
        for (char* c = kn; *c; ++c) if (*c == ';' || *c == ' ') { *c = 0; break; }
        { Target t = ParseTarget(kn); g_devPushVk = kn[0] && t.kind == T_KEY ? t.value : 0; }
        GetPrivateProfileStringA("Developer", "InterrogationPullKey", "", kn, sizeof(kn), ini);
        for (char* c = kn; *c; ++c) if (*c == ';' || *c == ' ') { *c = 0; break; }
        { Target t = ParseTarget(kn); g_devPullVk = kn[0] && t.kind == T_KEY ? t.value : 0; }
        GetPrivateProfileStringA("Developer", "FetchEnemyKey", "", kn, sizeof(kn), ini);        // v1.99 rig
        for (char* c = kn; *c; ++c) if (*c == ';' || *c == ' ') { *c = 0; break; }
        Target ft = ParseTarget(kn); g_fetchVk = kn[0] && ft.kind == T_KEY ? ft.value : 0;
        GetPrivateProfileStringA("Developer", "PistolSlaughterKey", "", kn, sizeof(kn), ini);   // v1.78 test
        for (char* c = kn; *c; ++c) if (*c == ';' || *c == ' ') { *c = 0; break; }
        Target pt = ParseTarget(kn); g_psVk = kn[0] && pt.kind == T_KEY ? pt.value : 0;
        { char sb[32]; GetPrivateProfileStringA("Developer", "PistolSlaughterSlowmo", "1.6", sb, sizeof(sb), ini); g_psSlow = (float)atof(sb); if (g_psSlow < 1.0f) g_psSlow = 1.0f; }
        { char sb[32]; GetPrivateProfileStringA("Developer", "PistolSlaughterGrey", "0.75", sb, sizeof(sb), ini); g_psStrength = (float)atof(sb); if (g_psStrength < 0) g_psStrength = 0; if (g_psStrength > 1) g_psStrength = 1; }
        g_limitMon = GetPrivateProfileIntA("Developer", "LimitMonitor", 1, ini) ? 1 : 0;           // v1.65
        g_limitMin = (int)GetPrivateProfileIntA("Developer", "LimitSummaryMinutes", 5, ini); if (g_limitMin < 1) g_limitMin = 1;
        Log("limit monitor: %s", g_limitMon ? "on (LIMITS lines in this log)" : "off");
        GetPrivateProfileStringA("Developer", "PoolLift", "0.03", kn, sizeof(kn), ini); g_poolLift = (float)atof(kn); }
    if (g_goreCritPct < 5) g_goreCritPct = 5; if (g_goreCritPct > 100) g_goreCritPct = 100;
    {   // v0.50.8: critical head-shot hook (always installed; does nothing unless GunfireHeads = 3)
        static const BYTE want[6] = { 0x8B, 0x8B, 0xD0, 0x09, 0x00, 0x00 };
        if (!memcmp((void*)0x4148F7, want, 6)) { PatchJmpOrCall(0x4148F7, 0xE9, (void*)Stub_Crit, 6); Log("gore: critical head-shot hook at 004148F7"); }
        else Log("gore: critical head-shot site not as expected - skipped");
    }
    g_goreWorld   = (int)GetPrivateProfileIntA("Gore", "WorldBlood", 1, ini);                 // v0.46
    if (g_goreWorld < 0) g_goreWorld = 0; if (g_goreWorld > 2) g_goreWorld = 2;
    if (g_goreHeads < 0) g_goreHeads = 0; if (g_goreHeads > 2) g_goreHeads = 2;
    if (g_goreBullet < 0) g_goreBullet = 0; if (g_goreBullet > 3) g_goreBullet = 3;
    srand(GetTickCount());
    // the two stubs and their skip targets: 0x411FA5 + 2 + 0x7B = 0x412022, 0x414F41 + 2 + 0x69 = 0x414FAC
    bool a = PatchGibDecision(0x411F9C, (void*)Stub_GibHeadUpdate, 0x7B, "corpse update");
    bool b = PatchGibDecision(0x414F38, (void*)Stub_GibHeadCreate, 0x69, "corpse creation");
    if (a != b) Log("gore: only one of the two head-gib checks could be hooked - the other keeps the exe's behaviour");
    // G4a: every gib call that can be a head gib (anim triggers on the corpse / at creation, gunfire, explosions)
    for (DWORD site : { 0x41201Au, 0x415203u, 0x414A1Bu, 0x414AF8u, 0x414886u }) PatchCall(site, (void*)Wrap_Gib, 0x411870);
    // G4b
    PatchCall(0x41F4C1, (void*)Hook_BulletMark, 0x52F820);
    InstallGoreLimits();   // v0.46
    InstallGunCamera();    // v0.50
    if (*(BYTE*)0x52EA24 == 0x3D) Log("gore: character decal memory %u KB (retail 100 KB), %d decal records free", ArenaLimit() / 1024, FreeDecalRecords());
    else Log("gore: decal memory check not as expected at 0052EA24 - extra decals stay off");
    static const char* hn[3] = { "Off", "Random 50-50", "Always" }, *bn[4] = { "Normal", "Bigger", "Heavy", "Normal + splat" };
    Log("gore: Exploding heads %s, Wound variation %s, Blood on clothes %s, Bullet hit blood %s", hn[g_goreHeads], g_goreVary ? "on" : "off",
        g_goreClothes ? "on" : "off", bn[g_goreBullet]);
    Log("gore: head gib timing 'on the shot' is not available: pun.exe gibs only corpses (0x411870); the living victim has no gib code");
}

// ---------------------------------------------------------------- v0.10: button prompts
// (a) Hint text. Every "%s grab", "%s Quick Kill", "Press %s" ... prompt gets its key name from
//     0x46D3F0 (bindings, action) -> name. We replace that function: it looks up which pad button
//     sends the bound key (or mouse button) in the active layer and returns that button's icon
//     character from the game's own fonts (0x82 = Xbox A ... 0xB3 = PlayStation Cross ...).
//     No match, no controller or Style=Keyboard -> the normal key name, exactly like before.
// (b) Interrogation choice. The PC HUD (0x464990) prints the four key letters W/A/S/D in the middle.
//     With a controller we skip those four text calls and draw the console stick picture instead
//     (int_analog_center/up/down/left/right.tga, which the PC port still loads - as "wasd.tga").
enum { ST_KEYBOARD = 0, ST_XBOX, ST_PLAYSTATION, ST_DECK, ST_AUTO };
static const char* kStyleNames[] = { "Keyboard", "Xbox", "PlayStation", "SteamDeck", "Auto" };

static int PromptStyleNow()
{
    if (!g_pad) return ST_KEYBOARD;
    if (g_cfg.promptStyle != ST_AUTO) return g_cfg.promptStyle;
    if (g_padType == SDL_GAMEPAD_TYPE_PS3 || g_padType == SDL_GAMEPAD_TYPE_PS4 || g_padType == SDL_GAMEPAD_TYPE_PS5)
        return ST_PLAYSTATION;
    return ST_XBOX;
}

// icon character per pad input and style (0 = no icon: use kTextName)
//                                   A     B     X     Y     LB    RB    LT    RT    L3    R3   Back Start  DUp  DDown DLeft DRight LSup LSdn LSlt LSrt
static const BYTE kIconXbox[P_COUNT] = { 0x82, 0x85, 0x83, 0x84, 0x87, 0x86, 0x88, 0x8A, 0x89, 0x8B, 0,   0,   0x8D, 0x8E, 0x90, 0x8F, 0x89, 0x89, 0x89, 0x89 };
static const BYTE kIconPS[P_COUNT]   = { 0xB3, 0xB6, 0xB4, 0xB5, 0xB7, 0xBA, 0xB8, 0xBB, 0xB9, 0xBC, 0,   0,   0xAF, 0xB0, 0xB2, 0xB1, 0xB9, 0xB9, 0xB9, 0xB9 };
// v0.21 three-style font (misc.vpp from the v0.21 package): the Xbox (0x82-0x90) and PlayStation (0xAF-0xBC)
// icons are the game's originals again; the Steam Deck icons have their own codes (accented capitals that
// English text never uses): A C3, X C5, Y C6, B CC, L1 CD, R1 CE, L2 CF, R2 D0, L stick D2, R stick D3,
// L3 D4, R3 D5, D-pad up D8 / down D9 / right DA / left DB; Menu 0x80, View 0x81 (were blank).
static const BYTE kIconDeck[P_COUNT] = { 0xC3, 0xCC, 0xC5, 0xC6, 0xCD, 0xCE, 0xCF, 0xD0, 0xD4, 0xD5, 0x81, 0x80, 0xD8, 0xD9, 0xDB, 0xDA, 0xD2, 0xD2, 0xD2, 0xD2 };
// which button wins when several send the same key (crouch C is on LB and L3 -> LB)
static const int kPromptOrder[] = { P_SOUTH, P_WEST, P_NORTH, P_EAST, P_RB, P_LB, P_RT, P_LT, P_R3, P_L3,
                                    P_DUP, P_DDOWN, P_DLEFT, P_DRIGHT, P_START, P_BACK,
                                    P_LS_UP, P_LS_DOWN, P_LS_LEFT, P_LS_RIGHT };
static char g_iconStr[256][2];
static int  g_promptLogs = 0;

static const char* PromptFor(int key, int mouse, bool keyNamed, int* which)
{
    int style = PromptStyleNow();
    if (style == ST_KEYBOARD) return nullptr;
    const BYTE* icons = style == ST_PLAYSTATION ? kIconPS : style == ST_DECK ? kIconDeck : kIconXbox;
    for (int k = 0; k < P_COUNT; ++k) {
        int i = kPromptOrder[k];
        const Target* t = &g_cfg.map[i];
        if (InterrogationForcePhase() && g_cfg.interMap[i].kind != T_NONE) t = &g_cfg.interMap[i];
        else if (g_holdingHostage && g_cfg.hostageMap[i].kind != T_NONE) t = &g_cfg.hostageMap[i];
        bool match;
        if (keyNamed) match = t->kind == T_KEY && VkToScan(t->value) == key;
        else match = (t->kind == T_MOUSE_BUTTON && t->value == mouse) ||
                     (t->kind == T_WHEEL && ((t->value > 0 && mouse == 8) || (t->value < 0 && mouse == 9)));
        if (!match) continue;
        *which = i;
        if (icons[i]) return g_iconStr[icons[i]];
        if (i == P_BACK)  return style == ST_PLAYSTATION ? "Select" : "Back";
        if (i == P_START) return "Start";
        return nullptr;
    }
    return nullptr;
}

typedef const char* (__cdecl* NameFn_t)(int);
// replaces 0x46D3F0: cdecl (bindings, action) -> name.  Bindings: 16 bytes per action,
// +0x28 key (DirectInput scan code), +0x30 mouse button (0 L, 1 R, 2 M, 8 wheel up, 9 wheel down)
static const char* __cdecl Hook_ActionName(int binds, int action)
{
    int key = 0, mouse = 0;
    __try { key = *(int*)(binds + action * 16 + 0x28); mouse = *(int*)(binds + action * 16 + 0x30); }
    __except (1) { return "?"; }
    const char* name = ((NameFn_t)0x46CE30)(key);
    bool keyNamed = name && *name;
    if (!keyNamed) name = ((NameFn_t)0x46D2F0)(mouse);
    int which = -1;
    const char* icon = PromptFor(key, mouse, keyNamed, &which);
    // v0.13.1: many actions have a key AND a mouse button (fire = LCtrl + LClick, left-hand fire / throw
    // held = Z + RClick). The game names the key, but the pad sends the mouse button -> try that too.
    if (!icon && keyNamed && mouse >= 0 && mouse <= 9) {
        const char* mn = ((NameFn_t)0x46D2F0)(mouse);
        if (mn && *mn) icon = PromptFor(key, mouse, false, &which);
    }
    // v0.12.1: the help prompt stays on screen for a moment after the break, when [Interrogation] no longer
    // applies - keep showing the help button's icon instead of the key name (J)
    if (!icon && keyNamed && g_cfg.helpKeyScan > 0 && key == g_cfg.helpKeyScan && PromptStyleNow() != ST_KEYBOARD) {
        int style = PromptStyleNow();
        const BYTE* icons = style == ST_PLAYSTATION ? kIconPS : style == ST_DECK ? kIconDeck : kIconXbox;
        for (int k = 0; k < P_COUNT && !icon; ++k) {
            int i = kPromptOrder[k];
            if (g_cfg.interMap[i].kind == T_KEY && VkToScan(g_cfg.interMap[i].value) == key && icons[i]) {
                icon = g_iconStr[icons[i]]; which = i;
            }
        }
    }
    static DWORD seen[64]; static int nSeen = 0;
    DWORD sig = (DWORD)action << 16 | (DWORD)(which + 1) << 8 | (InterrogationForcePhase() ? 1 : 0) | (g_holdingHostage ? 2 : 0);
    bool fresh = true;
    for (int k = 0; k < nSeen; ++k) if (seen[k] == sig) { fresh = false; break; }
    if (fresh && nSeen < 64) seen[nSeen++] = sig;
    if (g_cfg.logPrompts && fresh && g_promptLogs < 64) {
        ++g_promptLogs;
        Log("prompt: action %d (%s) -> %s%s", action, name && *name ? name : "?",
            which >= 0 ? kPadNames[which] : "no pad button", icon ? "" : " (text)");
    }
    if (icon) return icon;
    return (name && *name) ? name : "?";
}

static void InstallPromptHook()
{
    for (int c = 0; c < 256; ++c) { g_iconStr[c][0] = (char)c; g_iconStr[c][1] = 0; }
    BYTE* p = (BYTE*)0x46D3F0;
    static const BYTE expect[6] = { 0x81, 0xEC, 0x84, 0x00, 0x00, 0x00 };
    if (memcmp(p, expect, 6)) { Log("prompt hook: 0x46D3F0 not as expected - skipped"); return; }
    DWORD old; VirtualProtect(p, 6, PAGE_EXECUTE_READWRITE, &old);
    p[0] = 0xE9; *(LONG*)(p + 1) = (LONG)((DWORD)Hook_ActionName - (0x46D3F0 + 5)); p[5] = 0x90;
    VirtualProtect(p, 6, old, &old);
    Log("prompt hook installed (style %s)", kStyleNames[g_cfg.promptStyle]);
}

// (b) the stick picture
static const char* kStickTex[5] = { "int_analog_center.tga", "int_analog_up.tga", "int_analog_down.tga",
                                    "int_analog_left.tga", "int_analog_right.tga" };
static const DWORD kStickHandles = 0x61FA7C;   // 5 texture handles the HUD init fills (center, up, down, left, right)
static bool g_stickTexOk = false;

static void InstallStickTextures()
{
    // the HUD init (0x465360) loads 5 textures, all "wasd.tga" on PC: give them their console names back
    static const DWORD push[5] = { 0x4653C5, 0x4653D1, 0x4653E2, 0x4653F3, 0x465404 };
    for (int i = 0; i < 5; ++i) {
        BYTE* p = (BYTE*)push[i];
        if (p[0] != 0x68 || *(DWORD*)(p + 1) != 0x5FA544) { Log("stick pictures: 0x%06X not as expected - skipped", push[i]); return; }
    }
    for (int i = 0; i < 5; ++i) {
        BYTE* p = (BYTE*)push[i]; DWORD old;
        VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old);
        *(const char**)(p + 1) = kStickTex[i];
        VirtualProtect(p, 5, old, &old);
    }
    g_stickTexOk = true;
    Log("stick pictures: HUD loads int_analog_*.tga again");
}

// ---------------------------------------------------------------- v0.42: HUD size (Display page)
// The game draws HUD pictures at their texture size and HUD text at font size, at pixel positions from hud.tbl
// (blocks #640x480..#1280x960, picked by 0x463CA0; the widescreen fix re-anchors them to the real screen). So the
// HUD gets small at high resolutions. While the whole HUD draws (0x465530, one call at 0x45DA12) every picture
// (0x510C80 / 0x510C20 / 0x510BE0) and text (0x5186B0 -> scaled text 0x518800) is enlarged by k around the
// nearest screen anchor (left / centre / right x top / middle / bottom, from the piece's centre). Pieces that touch
// an earlier piece of this frame use that piece's anchor, so a box, its icon and its text stay together.
// Positions the game computes from native text / picture sizes stay right, because the mapping is a plain
// enlargement around one point per group. Full-screen pieces (wider / taller than 60 % of the screen) stay as is.
// v0.43: 0 = Auto = the HUD keeps the same share of the screen as at 800 lines (Deck handheld = 100 %, 1080p TV
// = 135 %, 4K = 270 %), so handheld / docked need no setting change. Never smaller than the game size, max 300 %.
static const float kHudScales[] = { 0.0f, 1.0f, 1.25f, 1.5f, 1.75f, 2.0f, 2.25f, 2.5f, 3.0f };
static const char* kHudScaleNames[] = { "Auto", "Off (game size)", "125 %", "150 %", "175 %", "200 %", "225 %", "250 %", "300 %" };
static const int kHudScaleCount = 9;
static const float kHudAutoRefH = 800.0f;
static int   g_hudScaleIdx = 0;              // [Display] HudSize (v0.43; the v0.42 key HudScale is not read)
static float HudScaleNow()
{
    if (g_hudScaleIdx > 0 && g_hudScaleIdx < kHudScaleCount) return kHudScales[g_hudScaleIdx];
    int h = *(volatile int*)0x913254;
    float k = (h > 0) ? (float)h / kHudAutoRefH : 1.0f;
    if (k < 1.0f) k = 1.0f;
    if (k > 3.0f) k = 3.0f;
    return (int)(k * 20.0f + 0.5f) / 20.0f;   // steps of 5 %
}
static volatile BYTE g_hudScaling = 0;       // 1 while the HUD draws with k != 1
// v1.53: 1 while the plugin's own ENLARGED text (0x518800 with k) draws: its letters come back through the picture
// hook (0x518964 -> 0x510C20) already enlarged and must not be enlarged a second time. They were (k x k = 2.25 at
// 150 %): caption box / button prompt text (0x466AD0, clipped to its 1.5 x box) got cut off on 1080p+ (testers).
static volatile BYTE g_hudInText = 0;
static float g_hudK = 1.0f;
struct HudGroup { float x0, y0, x1, y1, ax, ay; };
// v0.55.1: was 64 - the HUD draws ~80 pieces a frame (more with the early development HUD); pieces past the limit
// were scaled around their own anchor and drifted away from their box / icon / numbers
static const int kHudGroupMax = 1024;
static HudGroup g_hudGroups[kHudGroupMax]; static int g_hudGroupN = 0;
static DWORD g_hudPieces = 0, g_hudFrames = 0;

// v1.56 (Deck, HUD size 125 / 150 %): the interrogation meter (0x464150: bar, stress needle, "0.1" orange-zone timer) and
// the interrogation choice wheel (0x464990: GUN TENSION / CHOKE / PUNCH / FACE SMASH + stick) are drawn as pieces that
// do not touch, so each got its own screen-third anchor: on an 800-line screen the timer (below the bar) grew upwards and
// the bar downwards, and the wheel grew towards the screen centre's anchor - FACE SMASH landed on the A / Y prompts.
// Now each of the two is a BLOCK: every piece drawn inside it uses one anchor = the centre of the block's own pieces in
// the previous frame (native coordinates), so the block grows around its own middle and stays in one piece.
struct HudBlock { float x0, y0, x1, y1; int n; float ax, ay; bool ok; };
static HudBlock g_hudBlocks[2];
static int g_hudBlock = -1;
// v1.56b (Deck zoo1, long 2-line caption "COOPERATE, OR YOU WON'T LIVE TO REGRET IT."): inside a clip area moved by
// 0x510870 the game draws in LOCAL coordinates (origin = clip corner). Those pieces were anchored by SCREEN thirds, so in
// a box wider than a third of the screen the right end (local x ~414 -> "middle") grew around x 640 and landed inside
// the box (bright "]" overlap + a strip sticking out). While such a clip is set, every piece grows from local 0,0.
static volatile BYTE g_hudLocal = 0;
static void __cdecl HudBlockBegin(int i) { g_hudBlock = i; g_hudBlocks[i].n = 0; }
static void __cdecl HudBlockEnd(int i)
{
    HudBlock& b = g_hudBlocks[i];
    if (b.n > 0) {
        float ax = (b.x0 + b.x1) * 0.5f, ay = (b.y0 + b.y1) * 0.5f;
        if (!b.ok) Log("hud size: %s block %.0f,%.0f..%.0f,%.0f (%d pieces) -> grows around %.0f,%.0f", i ? "choice wheel" : "interrogation meter",
                       b.x0, b.y0, b.x1, b.y1, b.n, ax, ay);
        b.ax = ax; b.ay = ay; b.ok = true;
    }
    g_hudBlock = -1;
}
static bool HudAnchor(float x, float y, float w, float h, float* ax, float* ay)
{
    float W = (float)*(volatile int*)0x913250, H = (float)*(volatile int*)0x913254;
    if (W < 16 || H < 16 || w <= 0 || h <= 0) return false;
    if (w > W * 0.6f || h > H * 0.6f) return false;
    if (g_hudLocal) { *ax = 0.0f; *ay = 0.0f; return true; }
    if (g_hudBlock >= 0) {
        HudBlock& b = g_hudBlocks[g_hudBlock];
        if (b.n++ == 0) { b.x0 = x; b.y0 = y; b.x1 = x + w; b.y1 = y + h; }
        else { b.x0 = min(b.x0, x); b.y0 = min(b.y0, y); b.x1 = max(b.x1, x + w); b.y1 = max(b.y1, y + h); }
        if (b.ok) { *ax = b.ax; *ay = b.ay; return true; }
    }
    const float m = 3.0f;
    for (int i = 0; i < g_hudGroupN; ++i) {
        const HudGroup& g = g_hudGroups[i];
        if (x < g.x1 + m && x + w > g.x0 - m && y < g.y1 + m && y + h > g.y0 - m) {
            *ax = g.ax; *ay = g.ay;
            if (g_hudGroupN < kHudGroupMax) g_hudGroups[g_hudGroupN++] = { x, y, x + w, y + h, g.ax, g.ay };
            return true;
        }
    }
    float cx = x + w * 0.5f, cy = y + h * 0.5f;
    *ax = cx < W / 3 ? 0.0f : cx > W * 2 / 3 ? W : W * 0.5f;
    *ay = cy < H / 3 ? 0.0f : cy > H * 2 / 3 ? H : H * 0.5f;
    if (g_hudGroupN < kHudGroupMax) g_hudGroups[g_hudGroupN++] = { x, y, x + w, y + h, *ax, *ay };
    return true;
}
static int HudRound(float v) { return (int)floorf(v + 0.5f); }
// v1.53 diag (captions / prompts cut off at HUD size > 100 %): after a small clip area, log the next pieces drawn
static int g_hudDiagLines = 0, g_hudDiagFollow = 0;
static const int kHudDiagMax = 0;      // v1.53: diag found the cause - off (raise to log again)
static void HudDiagPiece(const char* what, void* ret, float x, float y, float w, float h, float ax, float ay, const char* t)
{
    if (g_hudDiagFollow <= 0 || g_hudDiagLines >= kHudDiagMax) return;
    --g_hudDiagFollow; ++g_hudDiagLines;
    Log("hud diag   %s from %08X: %.0f,%.0f %.0fx%.0f anchor %.0f,%.0f%s%s%s", what, (DWORD)(size_t)ret, x, y, w, h, ax, ay,
        t ? " \"" : "", t ? t : "", t ? "\"" : "");
}

typedef int (__cdecl* Pic80_t)(int, int, int, DWORD, DWORD);
typedef int (__cdecl* Pic20_t)(int, int, int, int, int, int, int, int, int, int, int, DWORD, DWORD, int);
typedef int (__cdecl* Quad_t)(int, float*, float*, float*, float*, DWORD, DWORD);
typedef int (__cdecl* Text_t)(int, int, const char*, int, DWORD, DWORD);
typedef int (__cdecl* TextK_t)(int, int, DWORD, DWORD, const char*, int, DWORD, DWORD);
static DWORD FBits(float f) { DWORD d; memcpy(&d, &f, 4); return d; }

// v0.65 diag: while the black & white screen is drawn (g_fxBwAt = last b&w draw), log every picture / rectangle that
// covers at least half the screen, with the game code that drew it (Deck line = something squeezed to 4:3 by the
// Widescreen Fix before the b&w copy). At most 40 lines per game run.
static DWORD g_fxBwAt = 0;
static int g_fxBigLogs = 0;
static void FxBigLog(const char* what, int tex, int x, int y, int w, int h, void* ret)
{
    if (!g_fxBwAt || GetTickCount() - g_fxBwAt > 300 || g_fxBigLogs >= 40) return;
    int W = *(volatile int*)0x913250, H = *(volatile int*)0x913254;
    if (w < W / 2 && h < H / 2) return;
    ++g_fxBigLogs;
    Log("fx big %s: tex %d at %d,%d %dx%d (screen %dx%d) from %08X", what, tex, x, y, w, h, W, H, (DWORD)(size_t)ret);
}
static int __cdecl HudPic20(int tex, int x, int y, int w, int h, int u0, int v0, int u1, int v1, int fx, int fy,
                            DWORD a, DWORD b, int z)
{
    FxBigLog("picture", tex, x, y, w, h, _ReturnAddress());
    float ax, ay;
    if (g_hudScaling && !g_hudInText && tex != -1 && HudAnchor((float)x, (float)y, (float)w, (float)h, &ax, &ay)) {
        ++g_hudPieces;
        HudDiagPiece("picture", _ReturnAddress(), (float)x, (float)y, (float)w, (float)h, ax, ay, 0);
        float k = g_hudK;
        int nx = HudRound(ax + (x - ax) * k), ny = HudRound(ay + (y - ay) * k);
        int nx1 = HudRound(ax + (x + w - ax) * k), ny1 = HudRound(ay + (y + h - ay) * k);
        x = nx; y = ny; w = nx1 - nx; h = ny1 - ny;
        if (w < 1) w = 1; if (h < 1) h = 1;
    }
    return ((Pic20_t)0x510C20)(tex, x, y, w, h, u0, v0, u1, v1, fx, fy, a, b, z);
}
static int __cdecl HudPic80(int tex, int x, int y, DWORD a, DWORD b)
{
    if (g_fxBwAt && GetTickCount() - g_fxBwAt < 300) {
        int w0 = 0, h0 = 0;
        __try { ((void (__cdecl*)(int, int*, int*))0x50BEB0)(tex, &w0, &h0); } __except (1) { w0 = h0 = 0; }
        FxBigLog("picture80", tex, x, y, w0, h0, _ReturnAddress());
    }
    if (g_hudScaling && !g_hudInText && tex != -1) {
        int w = 0, h = 0;
        __try { ((void (__cdecl*)(int, int*, int*))0x50BEB0)(tex, &w, &h); } __except (1) { w = h = 0; }
        if (w > 0 && h > 0 && !(w > *(volatile int*)0x913250 * 0.6f || h > *(volatile int*)0x913254 * 0.6f))
            return HudPic20(tex, x, y, w, h, 0, 0, w, h, 0, 0, a, b, 0);
    }
    return ((Pic80_t)0x510C80)(tex, x, y, a, b);
}
static int __cdecl HudQuad(int tex, float* xs, float* ys, float* us, float* vs, DWORD a, DWORD b)
{
    if (g_hudScaling && !g_hudInText && tex != -1 && xs && ys) {
        float x0 = xs[0], x1 = xs[0], y0 = ys[0], y1 = ys[0];
        for (int i = 1; i < 4; ++i) { x0 = min(x0, xs[i]); x1 = max(x1, xs[i]); y0 = min(y0, ys[i]); y1 = max(y1, ys[i]); }
        float ax, ay;
        if (HudAnchor(x0, y0, x1 - x0, y1 - y0, &ax, &ay)) {
            ++g_hudPieces;
            float nx[4], ny[4];
            for (int i = 0; i < 4; ++i) { nx[i] = ax + (xs[i] - ax) * g_hudK; ny[i] = ay + (ys[i] - ay) * g_hudK; }
            return ((Quad_t)0x510BE0)(tex, nx, ny, us, vs, a, b);
        }
    }
    return ((Quad_t)0x510BE0)(tex, xs, ys, us, vs, a, b);
}
static int __cdecl HudText(int x, int y, const char* text, int font, DWORD sx, DWORD sy)
{
    if (g_hudScaling && text && *text) {
        int w = 0, h = 0;
        __try { ((void (__cdecl*)(int*, int*, const char*, int, int))0x5185E0)(&w, &h, text, (int)strlen(text), font); }
        __except (1) { w = h = 0; }
        float ax, ay;
        if (w > 0 && h > 0 && HudAnchor((float)x, (float)y, (float)w, (float)h, &ax, &ay)) {
            ++g_hudPieces;
            HudDiagPiece("text", _ReturnAddress(), (float)x, (float)y, (float)w, (float)h, ax, ay, text);
            float k = g_hudK;
            g_hudInText = 1;
            int r = ((TextK_t)0x518800)(HudRound(ax + (x - ax) * k), HudRound(ay + (y - ay) * k), FBits(k), FBits(k),
                                        text, font, sx, sy);
            g_hudInText = 0;
            return r;
        }
    }
    return ((Text_t)0x5186B0)(x, y, text, font, sx, sy);
}
// v0.82 (tester, 1080p+): captions / subtitles were cut off with HUD size above 100 %. The HUD clips some pieces
// with the viewport set by 0x510870(x, y, w, h) (speaker caption box 0x466AD0, typed-out subtitles 0x46C210 /
// 0x46C7B0, bar fills 0x46A4D0, map 0x466350 ...): the text was enlarged, the clip area was not. While the HUD
// scales, a clip area smaller than 60 % of the screen is enlarged with the same anchor as its pieces. Full-screen
// resets (wider / taller than 60 %) pass unchanged.
typedef void (__cdecl* Viewport_t)(int, int, int, int);
static DWORD g_hudClips = 0;
static void __cdecl HudViewport(int x, int y, int w, int h)
{
    float ax = -1, ay = -1;
    int x0 = x, y0 = y, w0 = w, h0 = h;
    int SW = *(volatile int*)0x913250, SH = *(volatile int*)0x913254;
    bool small = w > 0 && h > 0 && w <= SW * 0.6f && h <= SH * 0.6f;
    g_hudLocal = 0;                                     // the clip itself is in screen coordinates
    if (g_hudScaling && w > 0 && h > 0 && HudAnchor((float)x, (float)y, (float)w, (float)h, &ax, &ay)) {
        ++g_hudClips;
        float k = g_hudK;
        int nx = HudRound(ax + (x - ax) * k), ny = HudRound(ay + (y - ay) * k);
        int nx1 = HudRound(ax + (x + w - ax) * k), ny1 = HudRound(ay + (y + h - ay) * k);
        x = nx; y = ny; w = nx1 - nx; h = ny1 - ny;
        if (w < 1) w = 1; if (h < 1) h = 1;
    }
    // v1.60 (tester 1080p, HUD 150 %: "health low at the start"): the health bar fill 0x46A4D0 is cut by a full-HEIGHT
    // strip (0,0 169x1080 = bar right end at full health). Too tall for HudAnchor, so it stayed native while the bar
    // grew 1.5x -> only half the bar showed (k 1.8: a third). A strip = scale only its narrow side, anchored by screen
    // thirds like the pieces in it (bar: left third -> 0).
    else if (g_hudScaling && w > 0 && h > 0 && SW >= 16 && SH >= 16) {
        float k = g_hudK;
        bool narrowX = w <= SW * 0.6f, narrowY = h <= SH * 0.6f;
        if (narrowX != narrowY) {
            ++g_hudClips;
            if (narrowX) {
                float cx = x + w * 0.5f, sx = cx < SW / 3.0f ? 0.0f : cx > SW * 2 / 3.0f ? (float)SW : SW * 0.5f;
                int nx = HudRound(sx + (x - sx) * k), nx1 = HudRound(sx + (x + w - sx) * k);
                x = nx; w = nx1 - nx; if (w < 1) w = 1;
            } else {
                float cy = y + h * 0.5f, sy = cy < SH / 3.0f ? 0.0f : cy > SH * 2 / 3.0f ? (float)SH : SH * 0.5f;
                int ny = HudRound(sy + (y - sy) * k), ny1 = HudRound(sy + (y + h - sy) * k);
                y = ny; h = ny1 - ny; if (h < 1) h = 1;
            }
        }
    }
    ((Viewport_t)0x510870)(x, y, w, h);
    g_hudLocal = (g_hudScaling && ax >= 0 && (x0 != 0 || y0 != 0)) ? 1 : 0;   // v1.56b: pieces after this are local
    static DWORD seen[48]; static int seenN = 0;                  // v1.53b: each clip area once (in a level only)
    DWORD key = (DWORD)(size_t)_ReturnAddress() * 31u + (DWORD)w0 * 13u + (DWORD)h0;   // v1.53c: not x / y (the caption box slides in)
    bool fresh = true;
    for (int i = 0; i < seenN; ++i) if (seen[i] == key) { fresh = false; break; }
    if (small && fresh && g_hudScaling && g_hudDiagLines < kHudDiagMax) {   // v1.53 diag
        if (seenN < 48) seen[seenN++] = key;
        ++g_hudDiagLines; g_hudDiagFollow = 16;
        Log("hud diag clip from %08X%s: %d,%d %dx%d -> %d,%d %dx%d anchor %.0f,%.0f | game stored %d,%d..%d,%d (screen %dx%d k %.2f)",
            (DWORD)(size_t)_ReturnAddress(), g_hudScaling ? "" : " OUTSIDE the scaled HUD", x0, y0, w0, h0, x, y, w, h, ax, ay,
            *(volatile int*)0x91325C, *(volatile int*)0x913260, *(volatile int*)0x913270, *(volatile int*)0x913278, SW, SH, g_hudK);
    }
}
// ---- v1.69 (user, Nov 24): BETA INTERROGATION ([Beta] Interrogation2004, menu Restored content). The 2004 press
// shots show interrogations with NO meter: you hurt the enemy enough, without killing him, to break him.
// Retail (notes\OLD_INTERROGATION_RESEARCH_2026-11-24.md): the victim has health +0xD8 and a separate composure +0x888
// (max +0x49C = his max health). Damage drains composure; the break check 0x4D04D0 (called at 0x4D9F3D) breaks him
// after 3 s with composure / max between 0.20 and 0.20 + Compliance Percent. The game itself sets composure = health
// for one victim state (+0x270 == 0x24, 0x4D48F0) - that is the old rule.
// Beta: the meter is not drawn (Hook_HudMeterCall), and for HURT interrogations (a damage type that does 1 - 999
// damage) composure = health right before every break check -> hurt him into the zone and keep him alive 3 s.
// THREAT interrogations (gun tension, chipper, railings, ... - only 0 or a kill's 1000+ damage) keep the fear rule.
// Damage types: pointers at group +0xCC + i*4 (i = 1..3), damage = int at +0.
static DWORD g_biGroup = 0; static int g_biHurt = 0;
static bool BetaIntHurt()
{
    DWORD g = *(volatile DWORD*)kCurrentInterrogation;
    if (!g) return false;
    if (g != g_biGroup) {
        g_biGroup = g; g_biHurt = 0;
        char dmg[64] = ""; int o = 0;
        for (int i = 1; i <= 3; ++i) {
            DWORD r = *(volatile DWORD*)(g + 0xCC + i * 4);
            if (r < 0x10000) continue;
            int d = *(volatile int*)r;
            o += _snprintf(dmg + o, sizeof(dmg) - o, "%s%d", o ? " / " : "", d);
            if (d > 0 && d < 1000) g_biHurt = 1;
        }
        Log("beta interrogation: damage %s -> %s", dmg[0] ? dmg : "none", g_biHurt ? "HURT (break by health, no meter)" : "THREAT (the game's fear rule, no meter)");
    }
    return g_biHurt != 0;
}
static void __cdecl Hook_IntBreak(DWORD a, DWORD b)
{
    if (g_betaInterrog) {
        __try {
            if (BetaIntHurt()) {
                DWORD v = ((DWORD (__cdecl*)(DWORD))0x4167C0)(*(volatile DWORD*)(b + 0x878));
                if (v) {
                    float hp = *(volatile float*)(v + 0xD8), mx = *(volatile float*)(v + 0x49C);
                    if (mx > 0) *(volatile float*)(v + 0x888) = hp < 0 ? 0 : (hp > mx ? mx : hp);
                }
            }
        } __except (1) {}
    }
    ((void (__cdecl*)(DWORD, DWORD))0x4D04D0)(a, b);
}
// v1.56: block wrappers at the two call sites in the HUD (0x465679 meter(player) - ESI also set by the caller;
// 0x46568D wheel(), no stack arguments). Registers are kept exactly as the game set them.
static DWORD g_fnHudMeter = 0x464150, g_fnHudWheel = 0x464990;
static __declspec(naked) void Hook_HudMeterCall()
{
    __asm {
        cmp  dword ptr [g_betaInterrog], 0   // v1.69: beta interrogation = no meter
        je   draw
        ret
    draw:
        pushad
        push 0
        call HudBlockBegin
        add  esp, 4
        popad
        push dword ptr [esp + 4]
        call dword ptr [g_fnHudMeter]
        add  esp, 4
        pushad
        push 0
        call HudBlockEnd
        add  esp, 4
        popad
        ret
    }
}
static __declspec(naked) void Hook_HudWheelCall()
{
    __asm {
        pushad
        push 1
        call HudBlockBegin
        add  esp, 4
        popad
        call dword ptr [g_fnHudWheel]
        pushad
        push 1
        call HudBlockEnd
        add  esp, 4
        popad
        ret
    }
}
static void AchFrame();
static int __cdecl Hook_HudRender(DWORD player)          // 0x45DA12 -> 0x465530 (the whole HUD)
{
    float k = HudScaleNow();
    g_hudK = k; g_hudGroupN = 0; g_hudLocal = 0;
    g_hudScaling = (k != 1.0f && !g_enhOpen && !g_photo) ? 1 : 0;
    int r = ((int (__cdecl*)(DWORD))0x465530)(player);
    g_hudScaling = 0; g_hudBlock = -1; g_hudLocal = 0;
    if (!g_photo) { __try { AchFrame(); } __except (1) {} }   // v0.68: achievements in levels
    if (k != 1.0f && !g_enhOpen && !g_photo && ++g_hudFrames == 300) Log("hud size: x%.2f, %lu pieces + %lu clip areas scaled in 300 frames, %d groups last frame",
                                              k, g_hudPieces, g_hudClips, g_hudGroupN);
    return r;
}

typedef void (__cdecl* DrawText_t)(int, int, const char*, int, DWORD, DWORD);
typedef void (__cdecl* DrawPic_t)(int, int, int, DWORD, DWORD);
static void DrawChoiceStick(int cx, int cy)
{
    float lx = Axis(SDL_GAMEPAD_AXIS_LEFTX), ly = Axis(SDL_GAMEPAD_AXIS_LEFTY);
    float dz = g_cfg.moveDeadzone;
    int idx = 0;                                       // 0 center 1 up 2 down 3 left 4 right
    if (fabsf(lx) > dz || fabsf(ly) > dz) {
        if (fabsf(lx) > fabsf(ly)) idx = lx > 0 ? 4 : 3;
        else                       idx = ly > 0 ? 2 : 1;
    }
    // v0.26: the stick picture follows the prompt style - mini.vpp (Extended Cut) carries three sets:
    //   int_analog_<dir>_x.tga Xbox (PC original), _p.tga PlayStation (PS2), _d.tga Steam Deck.
    // Not there (older mini.vpp) -> the picture the HUD loaded (int_analog_<dir>.tga), as before.
    static const char* kSets[3] = { "_x", "_p", "_d" };
    static int styled[3][5]; static bool looked[3] = { false, false, false };
    int style = PromptStyleNow(), set = style == ST_PLAYSTATION ? 1 : style == ST_DECK ? 2 : 0;
    if (!looked[set]) {
        looked[set] = true;
        int found = 0;
        // v1.60 (tester, PlayStation prompts, release 0.3.4): the release mini.vpp has no _p set (PS2-disc pictures), but
        // 0x50C750 returns a handle for a MISSING name too (a new blank 32x32 grey placeholder each time; PC test:
        // "ec_nopic.tga" -> 32x32) -> "5 of 5 found" and a grey square in the middle of the choice wheel that never
        // showed the direction. The stick pictures are 64x64: anything else = missing. (Names max 23 characters: a
        // longer one overruns the game's buffer and crashes it.)
        for (int i = 0; i < 5; ++i) {
            char nm[40]; const char* base = kStickTex[i];
            size_t n = strlen(base) - 4;                                      // without ".tga"
            snprintf(nm, sizeof(nm), "%.*s%s.tga", (int)n, base, kSets[set]);
            int h = -1, tw = 0, th = 0;
            __try { h = ((int (__cdecl*)(const char*, int))0x50C750)(nm, -1); } __except (1) { h = -1; }
            if (h >= 0) { __try { ((void (__cdecl*)(int, int*, int*))0x50BEB0)(h, &tw, &th); } __except (1) { tw = th = 0; } }
            if (tw != 64 || th != 64) h = -1;
            styled[set][i] = h; if (h >= 0) ++found;
        }
        if (found < 5) for (int i = 0; i < 5; ++i) styled[set][i] = -1;   // a whole set or none (no mixed sticks)
        Log("stick pictures (%s): %d of 5 found%s", kSets[set], found, found == 5 ? "" : " - using the HUD's own picture");
    }
    int tex = styled[set][idx] >= 0 ? styled[set][idx] : *(volatile int*)(kStickHandles + idx * 4);
    if (tex < 0) return;
    static int logged = 0;
    if (logged < 5) { ++logged; Log("stick picture: %s (texture %d) at %d,%d", kStickTex[idx], tex, cx, cy); }
    volatile DWORD* color = (volatile DWORD*)0x91327C;         // r,g,b,a set by 0x510B60
    DWORD saved = *color;
    *color = 0x00FFFFFF | (saved & 0xFF000000);                // full brightness, keep the HUD's fade
    HudPic80(tex, cx - 32, cy - 32, *(volatile DWORD*)0x6766D4, *(volatile DWORD*)0x6766D8);
    *color = saved;
}

// the four letter draws of the choice HUD: left 0x4651A0, up 0x465239, right 0x4652C0, down 0x46534D
static void __cdecl Hook_ChoiceLetter(int x, int y, const char* text, int font, DWORD sx, DWORD sy)
{
    if (!g_stickTexOk || PromptStyleNow() == ST_KEYBOARD) {   // v0.29: the stick picture follows the prompt style
        HudText(x, y, text, font, sx, sy);
        return;
    }
    // the "right" letter is drawn at (centre x + 5, centre y - font height / 2)
    if ((DWORD)_ReturnAddress() == 0x4652C5) {
        int h = ((int (__cdecl*)(int))0x5185B0)(-1);
        DrawChoiceStick(x - 5, y + h / 2);
    }
}

static void PatchCall(DWORD site, void* hook, DWORD expectedTarget);
static void InstallChoiceStick()
{
    InstallStickTextures();
    if (!g_stickTexOk) return;
    PatchCall(0x4651A0, (void*)Hook_ChoiceLetter, 0x5186B0);
    PatchCall(0x465239, (void*)Hook_ChoiceLetter, 0x5186B0);
    PatchCall(0x4652C0, (void*)Hook_ChoiceLetter, 0x5186B0);
    PatchCall(0x46534D, (void*)Hook_ChoiceLetter, 0x5186B0);
}

// ---------------------------------------------------------------- v0.13: tutorial texts for the pad
// Level / tutorial text tokens are expanded by 0x4670C0 (token string in EBX, returns the text), called
// only from 0x4678E0 at 0x46796A (LEA EBX,[ESP+0x10]; CALL 0x4670C0). With a controller we answer a few
// tokens ourselves; everything else goes to the game's function unchanged (EBX untouched).
//   STICK_CONFIG_MSG            "Use W, A, S, D to move around. Use the mouse to look around"
//                               -> "Use [L stick] to move around. Use [R stick] to look around"
//   INTERROGATION_INSTRUCTIONS  "Move the mouse"  -> "Move [L stick]"
//   LEFT_STICK / STICKS         console tokens    -> [L stick] / [L stick] [R stick]
static char g_tokenText[160];
static const char* __cdecl TokenOverride(const char* token)
{
    int style = PromptStyleNow();
    if (style == ST_KEYBOARD || !token) return nullptr;
    char l = (char)(style == ST_PLAYSTATION ? 0xB9 : style == ST_DECK ? 0xD2 : 0x89);     // left stick (PS: L3)
    char r = (char)(style == ST_PLAYSTATION ? 0xBC : style == ST_DECK ? 0xD3 : 0x8B);     // right stick (PS: R3)
    const char* out = nullptr;
    __try {
        if (!strncmp(token, "STICK_CONFIG_MSG", 16) && (token[16] == 0 || token[16] == '$')) {
            snprintf(g_tokenText, sizeof(g_tokenText), "Use %c to move around. Use %c to look around", l, r);
            out = g_tokenText;
        } else if (!strncmp(token, "INTERROGATION_INSTRUCTIONS", 26) && (token[26] == 0 || token[26] == '$')) {
            snprintf(g_tokenText, sizeof(g_tokenText), "Move %c", l);
            out = g_tokenText;
        } else if (!strncmp(token, "LEFT_STICK", 10) && (token[10] == 0 || token[10] == '$')) {
            snprintf(g_tokenText, sizeof(g_tokenText), "%c", l);
            out = g_tokenText;
        } else if (!strncmp(token, "STICKS", 6) && (token[6] == 0 || token[6] == '$')) {
            snprintf(g_tokenText, sizeof(g_tokenText), "%c %c", l, r);
            out = g_tokenText;
        }
    } __except (1) { out = nullptr; }
    if (out) {
        static int logged = 0;
        if (logged < 10) { ++logged; Log("tutorial text: %.40s -> pad version", token); }
    }
    return out;
}
static __declspec(naked) void Hook_Token()
{
    __asm {
        push ebx                // the token
        call TokenOverride
        add  esp, 4
        test eax, eax
        jz   game_token
        ret                     // our text (EAX), back to 0x46796F
    game_token:
        mov  eax, 0x4670C0
        jmp  eax                // the game's own function, same return address, EBX unchanged
    }
}

// ---------------------------------------------------------------- v0.13.1: quotes around icons
// Tutorial texts put some key names in quotes ("PRESS '$ALT_FIRE$' TO ..." -> "PRESS 'Z' ..."). With an
// icon that reads 'icon'. 0x4678E0 (src, dst, cdecl) expands those texts; we wrap its 4 calls and remove
// a pair of quotes around a single icon character.
static bool IsDeckIcon(BYTE c)
{
    static const BYTE k[] = { 0xC3, 0xC5, 0xC6, 0xCC, 0xCD, 0xCE, 0xCF, 0xD0, 0xD2, 0xD3, 0xD4, 0xD5, 0xD8, 0xD9, 0xDA, 0xDB };
    for (BYTE x : k) if (c == x) return true;
    return false;
}
static bool IsIconChar(BYTE c)
{
    if ((c >= 0x80 && c <= 0x90) || (c >= 0xAF && c <= 0xBC)) return true;
    return PromptStyleNow() == ST_DECK && IsDeckIcon(c);    // only then are these icons (else accented letters)
}
static bool IsQuoteChar(BYTE c) { return c == '\'' || c == '`' || c == '"' || c == 0x91 || c == 0x92 || c == 0x93 || c == 0x94; }
static void __cdecl Hook_ExpandText(const char* src, char* dst)
{
    ((void (__cdecl*)(const char*, char*))0x4678E0)(src, dst);
    if (PromptStyleNow() == ST_KEYBOARD || !dst) return;
    __try {
        // v0.21: the game's own D-pad tokens give the PlayStation D-pad (AF up, B0 down, B1 right, B2 left);
        // with the Xbox or Steam Deck style they become that style's D-pad
        int style = PromptStyleNow();
        if (style == ST_XBOX || style == ST_DECK) {
            static const BYTE xb[4] = { 0x8D, 0x8E, 0x8F, 0x90 }, dk[4] = { 0xD8, 0xD9, 0xDA, 0xDB };
            for (BYTE* q = (BYTE*)dst; *q; ++q)
                if (*q >= 0xAF && *q <= 0xB2) *q = (style == ST_DECK ? dk : xb)[*q - 0xAF];
        }
        BYTE* r = (BYTE*)dst; BYTE* w = (BYTE*)dst;
        while (*r) {
            if (IsQuoteChar(r[0]) && IsIconChar(r[1]) && r[2] && IsQuoteChar(r[2])) { *w++ = r[1]; r += 3; continue; }
            *w++ = *r++;
        }
        *w = 0;
    } __except (1) {}
}

// ---------------------------------------------------------------- v0.14: rumble
// The PC port removed the console force feedback (weapons.tbl still names an effect per weapon, the game
// reads it and throws it away; "Force Feedback Process" in the main loop is empty). We rebuild it:
//  - your shots: the weapon fire code plays the player's own fire sound (weapon def +0xBC) through
//    0x4613B0 only when the shooter is the player (enemies use 0x4FF320 instead). We wrap those calls,
//    find the weapon by its sound, and rumble with that weapon's console effect.
//  - explosions and other hits the game shakes the camera for: 0x404A90 (camera, amount, duration, freq).
struct RumbleFx { const char* name; float lo, hi; int ms; };
static const RumbleFx kFx[] = {      // weapons.tbl "$Force Feedback:" names (spelling as in the table)
    { "Pistol",            0.30f, 0.55f,  90 },
    { "Shotgun",           0.75f, 1.00f, 170 },
    { "Grendade Launcher", 0.60f, 0.90f, 220 },
    { "Auto Light",        0.20f, 0.35f,  55 },
    { "Auto Medium",       0.30f, 0.50f,  65 },
    { "Auto Strong",       0.45f, 0.70f,  75 },
    { "Melee",             0.35f, 0.60f, 100 },
};
struct WeaponFx { const char* weapon; int fx; };
static const WeaponFx kWeaponFx[] = {   // from the PS2 / PC weapons.tbl (identical)
    { "Colt 1911", 0 }, { "Remington 870", 1 }, { "Daewoo USAS12", 1 }, { "Grenade Launcher", 2 },
    { "LAW", 2 }, { "Ingram Mac 10", 3 }, { "OA-93", 3 }, { "Barret M-95", 1 }, { "Colt M16A4", 4 },
    { "AK103", 4 }, { "M-60", 5 }, { "HK MP5/40", 4 }, { "XM-29", 4 }, { "FlameThrower", 4 },
    { "Hunter", 0 }, { "357", 0 }, { "P90", 4 }, { "Desert Eagle", 0 }, { "melee weapon", 6 },
    { "BushwackerRifle", 4 }, { "BushwackerShotgun", 1 }, { "BushwackerRocket", 2 }, { "Turret", 5 },
    { "Jungle Turret", 5 }, { "Automated Turret", 5 }, { "Tank Main Gun", 5 }, { "Tank Machinegun", 5 },
};
static const DWORD kWeaponTable = 0x8017C8, kWeaponCount = 0x8017B8, kWeaponStride = 0x1D0;
static int g_rumbleLogs = 0;

static void Rumble(float lo, float hi, int ms, const char* why)
{
    if (!g_cfg.rumble || !g_pad || g_cfg.rumbleStrength <= 0) return;
    float k = g_cfg.rumbleStrength;
    auto u16 = [](float v) { if (v < 0) v = 0; if (v > 1) v = 1; return (Uint16)(v * 65535.0f); };
    SDL_RumbleGamepad(g_pad, u16(lo * k), u16(hi * k), (Uint32)ms);
    if (g_cfg.logRumble && g_rumbleLogs < 100) { ++g_rumbleLogs; Log("rumble: %s (%.2f / %.2f, %d ms)", why, lo * k, hi * k, ms); }
}

static int WeaponForFireSound(int sound)
{
    __try {
        int n = *(volatile int*)kWeaponCount;
        if (n < 0 || n > 64) return -1;
        for (int i = 0; i < n; ++i)
            if (*(volatile int*)(kWeaponTable + i * kWeaponStride + 0xBC) == sound) return i;
    } __except (1) {}
    return -1;
}

typedef int (__cdecl* PlaySound_t)(int, void*, int, int, DWORD, int);

// v0.14.1: quick kills, interrogations, punches and kicks have no rumble source left, but they all play
// sounds (foley names from foley.tbx, triggered by the animations in skeleton.tbl or by the kill code).
// Every sound goes through 0x4613B0 (sound id, pos, ...), so we watch all its calls and rumble for the
// impact sounds below. Ids are looked up by name with the game's own 0x461040 (name) -> id.
//   class: 0 light (choke, force)   1 medium (punch, kick, stab, knife)   2 heavy (finishers, deaths)
//          3 long (wood chipper / grinder / torch loops)   4 heartbeat (very light thump, console-style)
struct ImpactSound { const char* name; int cls; };
static const ImpactSound kImpact[] = {
    { "HEARTBEAT 1", 4 }, { "HEARTBEAT 2", 5 }, { "HEARTBEAT SLOW", 4 }, { "HEARTBEAT FAST", 4 },
    { "INT CHOKE 1", 0 }, { "INT CHOKE 2", 0 }, { "INT CHOKE 3", 0 }, { "INT CHOKE 4", 0 },
    { "INT CHOKE START", 0 }, { "INT CHOKE HIT 1", 1 }, { "INT CHOKE END", 1 }, { "INT CHOKE DIE", 2 },
    { "QK Force Down", 0 }, { "QK Force Up", 0 }, { "QK Push down", 0 }, { "QK PFake", 0 }, { "QK PTap", 0 },
    { "PUNCH HIGH", 1 }, { "PUNCH MID", 1 }, { "PUNCH LOW", 1 }, { "PUNCH END", 2 },
    { "MOV KICK NPC", 1 }, { "MOV KICK METAL", 1 }, { "DOOR KICK", 1 }, { "DOOR KICK METAL", 1 }, { "DOOR KICK WOOD", 1 },
    { "Body Drop", 1 }, { "BB SLAM", 2 },
    { "EK STAB START", 1 }, { "EK STAB 1", 1 }, { "EK STAB 2", 1 }, { "EK STAB HIT 1", 1 }, { "EK STAB HIT 2", 1 }, { "EK STAB END", 2 },
    { "EK_FACE_SMASH", 2 }, { "EK_CHOP_SLAM", 2 }, { "EK_CRUSH_DIE", 2 }, { "EK_SACRA_STAB", 2 }, { "EK_LICENSE_SLAM", 2 },
    { "WOOD CHIPPER START", 1 }, { "WOOD CHIPPER LOOP", 3 }, { "WOOD CHIPPER END", 2 },
    { "EK WOOD CHIPPER START", 1 }, { "EK WOOD CHIPPER DIE", 2 }, { "EK WOOD CHIPPER DIE 2", 2 }, { "EK WOOD CHIPPER END", 2 },
    { "EK GRIND START", 1 }, { "EK GRIND LOOP1", 3 }, { "EK GRIND IMPACT", 2 }, { "EK GRIND DIE", 2 }, { "EK GRIND END", 2 },
    { "EK TORCH START", 1 }, { "EK TORCH LOOP 2", 3 }, { "EK TORCH BURN", 1 }, { "EK TORCH DIE", 2 }, { "EK TORCH END", 1 },
    { "QK PSMSHOT", 2 }, { "QK Break Neck", 2 }, { "QK Break Neck 2", 2 }, { "QK HBack", 1 }, { "QK HChoke", 1 },
    { "QK HNutz", 1 }, { "QK HStab", 2 }, { "QK Jam Nose", 2 }, { "QK Knife 1", 1 }, { "QK Knife 2", 1 },
    { "QK Knife 3", 1 }, { "QK Knife 4", 1 }, { "QK Knife 5", 1 }, { "QK Knife 6", 1 }, { "QK Knife 7", 1 },
    { "QK PChest", 1 }, { "QK PHead", 2 }, { "QK PNutz", 1 }, { "QK PStom", 1 }, { "QK Knockout", 2 },
    { "QK Grenade", 2 }, { "QK Cleaver", 2 }, { "QK Bat Swing", 0 }, { "QK Bat Hit", 2 }, { "QK Flame Hit", 1 },
    { "QK Flame Mouth", 2 }, { "QK HBash", 2 }, { "QK HPstl", 2 }, { "QK HSwing", 1 }, { "QK LSwing", 1 },
    { "QK PSmash", 2 }, { "QK PLift", 1 }, { "QK SG Bash", 2 }, { "QK SG Jam", 2 }, { "QK TV MD", 2 },
    { "QK MACHINE TIP", 2 }, { "QK Crowbar", 2 }, { "QK Bottle", 2 }, { "QK TONFA EYE", 2 }, { "QK TONFA", 1 },
    { "QK KATANA", 2 }, { "QK Wrench", 2 }, { "QK Bear Trap", 2 }, { "QK_CASKET_GRENADE", 2 }, { "QK JEEP IMPALE", 2 },
    { "SL PUNCHHEAD", 1 }, { "SL FLIPKICK", 1 }, { "SL BACKSTAB", 2 }, { "SL HEADSTAB", 2 }, { "SL TOSSSTAB", 2 },
    { "SL UPPERCUT", 1 }, { "SL SHOULDER", 1 }, { "SL DIVETACKLE", 1 }, { "SL DIVEBASH", 2 },
    { "SL KNIFE R", 1 }, { "SL KNIFE L", 1 }, { "SL KNIFE B", 1 },
    { "RUSSIAN SMASH GROUND", 2 }, { "RUSSIAN PUNCH R HEAD", 1 }, { "RUSSIAN PUNCH R STOM", 1 }, { "RUSSIAN PUNCH R GRN", 1 },
    { "RUSSIAN PUNCH L GRN", 1 }, { "RUSSIAN PUNCH L HEAD", 1 }, { "RUSSIAN PUNCH L STOM", 1 },
};
static const RumbleFx kImpactFx[6] = {
    { "light",  0.25f, 0.35f,  90 },
    { "medium", 0.50f, 0.70f, 130 },
    { "heavy",  0.85f, 1.00f, 230 },
    { "long",   0.40f, 0.50f, 700 },
    { "heartbeat", 0.30f, 0.00f, 80 },   // "lub" - low motor only
    { "heartbeat", 0.18f, 0.00f, 60 },   // "dub"
};
static const int kMaxImpactIds = 160;
static int  g_impactId[kMaxImpactIds], g_impactIdx[kMaxImpactIds], g_impactCount = 0;
static int  g_impactTries = 0;
static void ResolveImpactSounds()
{
    if (g_impactCount > 0 || g_impactTries > 20) return;
    ++g_impactTries;
    typedef int (__cdecl* FoleyId_t)(const char*);
    for (int i = 0; i < (int)(sizeof(kImpact) / sizeof(kImpact[0])) && g_impactCount < kMaxImpactIds; ++i) {
        int id = -1;
        __try { id = ((FoleyId_t)0x461040)(kImpact[i].name); } __except (1) { id = -1; }
        if (id < 0) continue;
        g_impactId[g_impactCount] = id; g_impactIdx[g_impactCount] = i; ++g_impactCount;
    }
    Log("rumble: %d of %d impact sounds found", g_impactCount, (int)(sizeof(kImpact) / sizeof(kImpact[0])));
}

// v0.68: semi trailer KICKS bleed (Deck tests Nov 15). The interrogation's damage is the time-based neck press, so its
// +EffectDamage never fires on a kick (kicks do no damage there). The kick animation (pnsh_semi_hit) plays the foley
// "EK_SEMI_HIT" at the impact -> while the running group ([0x7E2DBC]) is "Harbor Semi Trailer" (its +EffectDeath id at
// group +0x20 = env_kill_semi), the silent blood_hit_0 burst is attached to the victim's head (NeckBurst; victim =
// handle at Punisher +0x878 / +0x87C -> 0x4A8D20). [Gore] SemiKickBlood=0 = off.
extern int g_envKillBlood;                                     // v0.86: replaces [Gore] SemiKickBlood
static void NeckBurst(DWORD corpse);
static void SemiKickBlood(int sound)
{
    static int kick = -2, semi = -2;
    __try {
        if (kick == -2) kick = ((int (__cdecl*)(const char*))0x461040)("EK_SEMI_HIT");
        if (sound != kick || kick < 0) return;
        DWORD grp = *(volatile DWORD*)0x7E2DBC;
        if (!grp) return;
        if (semi == -2) semi = ((int (__cdecl*)(const char*))0x40E440)("env_kill_semi");
        if (semi < 0 || *(volatile int*)(grp + 0x20) != semi) return;
        DWORD p = *(volatile DWORD*)0x6B70FC;
        if (!p) return;
        for (int k = 0; k < 2; ++k) {
            DWORD h = *(volatile DWORD*)(p + 0x878 + 4 * k);
            DWORD o = h ? ((DWORD (__cdecl*)(DWORD))0x4A8D20)(h) : 0;
            if (o && o != p) {
                static int logged = 0;
                if (logged++ < 6) Log("semi trailer: kick blood on victim %08X", o);
                NeckBurst(o);
                return;
            }
        }
    } __except (1) {}
}
static int __cdecl Hook_PlaySound(int sound, void* pos, int a3, int a4, DWORD a5, int a6)
{
    int r = ((PlaySound_t)0x4613B0)(sound, pos, a3, a4, a5, a6);
    if (g_envKillBlood && sound >= 0) SemiKickBlood(sound);    // v0.68 / v0.86
    if (!g_cfg.rumble || !g_pad || sound < 0) return r;
    // your shots: the player's own fire sound (weapon def +0xBC), played as a 2D sound (3rd argument 1)
    // only for the player's shots; enemy shots go through 0x4FF320, which plays its sounds in 3D (0) -
    // and some weapons use the same sound for both, which is why enemy fire rumbled in v0.14.1
    if (g_cfg.rumbleWeapons && a3 == 1) {
        int w = WeaponForFireSound(sound);
        if (w >= 0) {
            const char* name = (const char*)(kWeaponTable + w * kWeaponStride);   // $Name, 32 chars
            int fx = 4;                                                          // unknown weapon: Auto Medium
            __try {
                for (const WeaponFx& e : kWeaponFx) if (!_stricmp(name, e.weapon)) { fx = e.fx; break; }
            } __except (1) {}
            char why[64]; snprintf(why, sizeof(why), "shot, %.24s = %s", name, kFx[fx].name);
            Rumble(kFx[fx].lo, kFx[fx].hi, kFx[fx].ms, why);
            return r;
        }
    }
    ImpactRumble(sound);
    return r;
}

static void ImpactRumble(int sound)
{
    if (g_cfg.rumbleMelee && *(volatile int*)kWeaponCount > 0 && EnvKillSound(sound)) return;   // v0.19
    if (g_cfg.rumbleMelee) {
        if (*(volatile int*)kWeaponCount > 0) ResolveImpactSounds();      // tables loaded
        for (int k = 0; k < g_impactCount; ++k) {
            if (g_impactId[k] != sound) continue;
            const ImpactSound& e = kImpact[g_impactIdx[k]];
            // a quick kill picked by the chooser: light pulse now, heavy one at its DeathFrame.
            // Quick kills with props from the level (bat, crowbar, bottle, wrench ...) don't use the
            // chooser - they play a sound per swing / hit, so those rumble on their own sound.
            // Prop / environment quick kills (env_kills.tbl: bat, bottle, crowbar, TV, jeep ...) play one
            // sound at the start too; their kill moment comes from the death effect (OnEffect below).
            // Only a separate hit sound (QK Bat Hit) keeps its own strength.
            bool qk = !_strnicmp(e.name, "QK", 2);
            if (qk) ScheduleQuickKillRumble(e.name);
            if (qk && strstr(e.name, "Hit")) qk = false;
            const RumbleFx& f = kImpactFx[qk ? 0 : e.cls];
            char why[64]; snprintf(why, sizeof(why), "%s (%s)", e.name, f.name);
            Rumble(f.lo, f.hi, f.ms, why);
            break;
        }
    }
}

// v0.17: 2D sounds go through 0x461300 (sound, 0, -1, 1.0 - cdecl, 4 arguments) - the interrogation
// heartbeat ("Heartbeat 1" at 0x4D9C6B, "Heartbeat 2" at 0x4D9CFB, from 0x4D9490) is played this way.
typedef int (__cdecl* PlaySound2D_t)(int, int, int, DWORD);
static int __cdecl Hook_PlaySound2D(int sound, int a2, int a3, DWORD a4)
{
    int r = ((PlaySound2D_t)0x461300)(sound, a2, a3, a4);
    if (g_cfg.rumble && g_pad && sound >= 0) ImpactRumble(sound);
    return r;
}

// v0.16: the kill moment of a quick kill. Each quick kill has one sound, started at frame 2 of the
// animation, so the sound rumble came at the very start. quick_kills.tbl gives each kill a DeathFrame
// (table 0x7D11B0, 0x84 bytes per kill, DeathFrame at +0x74). The kill chooser 0x4C83F0 returns the
// chosen kill's entry; we catch that return value at its two calls (0x4CAA8F, 0x4CDF87) with a
// pass-through wrapper (works whatever its calling convention), and when the quick kill sound starts we
// schedule a heavy rumble (DeathFrame - 2) frames later.
static volatile DWORD g_qkEntry = 0, g_qkEntryAt = 0, g_qkRet = 0, g_qkCalls = 0;
static DWORD g_qkRumbleAt = 0, g_qkLastCalls = 0;
static void NoteChooserCalls()
{
    if (g_qkCalls != g_qkLastCalls) { g_qkLastCalls = g_qkCalls; g_qkEntryAt = GetTickCount(); }   // chooser ran
}
static __declspec(naked) void Hook_QuickKillChooser()
{
    __asm {
        pop  dword ptr [g_qkRet]       // caller's return address (the chooser is not recursive)
        mov  eax, 0x4C83F0
        call eax                       // arguments are where the chooser expects them
        mov  dword ptr [g_qkEntry], eax
        inc  dword ptr [g_qkCalls]
        push dword ptr [g_qkRet]
        ret
    }
}
static bool ScheduleQuickKillRumble(const char* sound)
{
    NoteChooserCalls();
    DWORD e = g_qkEntry;
    if (e < 0x7D11B0 || e >= 0x7D11B0 + 0x84 * 128 || (e - 0x7D11B0) % 0x84) return false;
    if (GetTickCount() - g_qkEntryAt > 3000) return false;                 // chosen too long ago
    int death = 0;
    __try { death = *(volatile int*)(e + 0x74); } __except (1) { return false; }
    if (death <= 2 || death > 400) return false;
    int ms = (int)((death - 2) * 1000.0f / g_cfg.qkFrameRate);
    g_qkRumbleAt = GetTickCount() + (DWORD)ms;
    if (!g_qkRumbleAt) g_qkRumbleAt = 1;
    g_qkEntryAt = GetTickCount() - 100000;     // used: later sounds of the same kill don't reschedule
    if (g_cfg.logRumble) Log("rumble: quick kill %s, kill moment at frame %d -> in %d ms", sound, death, ms);
    return true;
}
static void UpdateQuickKillRumble()
{
    NoteChooserCalls();
    if (g_qkRumbleAt && (LONG)(GetTickCount() - g_qkRumbleAt) >= 0) {
        g_qkRumbleAt = 0;
        Rumble(0.9f, 1.0f, 260, "quick kill - kill moment");
    }
}

// ---------------------------------------------------------------- v0.19: prop / environment quick kills
// env_kills.tbl "+Quickkill" groups: the Punisher's animation plays one sound at frame `sfx` (the start);
// the victim's animation has persona triggers at fixed frames - Pain_Blunt / Pain_Panic / Thrown follow
// a hit, Death_* is the kill (ragdoll / gib-head where there is no Death). Both animations start
// together, so when the start sound plays we schedule the hits (frame - sfx) / QuickKillFPS later.
// v0.18 rumbled on the death effect - but the game spawns it at the START of the kill, so now it is
// only used to tell apart kills that share a sound ("QK Bear Trap": bear trap, wall zap, missile).
struct EnvKill { const char* group; const char* sound; const char* effect; int sfx; int n; int ev[6][2]; };
static const EnvKill kEnvKills[] = {   // frame, class (1 medium hit, 2 heavy kill) - from env_kills.tbl
    { "Jungle Jeep Impale", "QK JEEP IMPALE", "env_kill_jp", 5, 2, { { 32, 1 }, { 72, 2 } } },
    { "Jungle Missile Exhaust", "QK Bear Trap", "", 1, 0, { { 0, 0 } } },
    { "Zoo Tiki Impale", "EK TIKI IMPALE", "env_kill_tiki", 2, 2, { { 40, 1 }, { 80, 2 } } },
    { "Zoo Sacrificial Kill", "EK_SACRA_STAB", "env_kill_sacr", 10, 4, { { 20, 1 }, { 68, 1 }, { 88, 1 }, { 112, 2 } } },
    { "Zoo Snake Kill", "EK_SNAKE_KILL", "env_kill_snake", 9, 3, { { 38, 1 }, { 108, 1 }, { 148, 1 } } },
    { "Mansion Bear Trap", "QK Bear Trap", "env_kill_bear_trp", 2, 1, { { 59, 2 } } },
    { "Mansion Elephant Tusk", "EK ELEPHANT IMPALE", "env_kill_tusk", 2, 2, { { 70, 1 }, { 93, 2 } } },
    { "Ma Through Window", "EK_THROUGH_WIN", "env_kill_ma_gcci", 1, 4, { { 36, 1 }, { 86, 1 }, { 172, 1 }, { 277, 2 } } },
    { "Mortuary Casket Grenade", "QK_CASKET_GRENADE", "env_kill_grn_cskt", 2, 3, { { 22, 1 }, { 46, 1 }, { 130, 1 } } },
    { "Fisk Weight Bench", "EK_MBENCH", "", 2, 3, { { 46, 1 }, { 71, 1 }, { 118, 2 } } },
    { "NYCrack Through Window", "THROUGH_WINDOW", "env_kill_truwin", 2, 2, { { 40, 2 }, { 54, 1 } } },
    { "Prison Transformer", "EK_TRANS_KILL", "env_kill_trans", 1, 2, { { 70, 1 }, { 93, 2 } } },
    { "Stark Wall Zap", "QK Bear Trap", "env_kill_wzap", 2, 1, { { 59, 2 } } },
    { "Bottle quick kill", "QK Bottle", "qk_bottle", 7, 2, { { 39, 2 }, { 53, 1 } } },
    { "Bat quick kill", "QK Bat Swing", "qk_bat", 7, 0, { { 0, 0 } } },          // "QK Bat Hit" sound does it
    { "Cleaver quick kill", "QK Cleaver", "qk_cleaver", 7, 2, { { 25, 2 }, { 110, 1 } } },
    { "Wrench quick kill", "QK Wrench", "qk_wrench", 7, 3, { { 28, 1 }, { 66, 2 }, { 83, 1 } } },
    { "Crowbar quick kill", "QK Crowbar", "qk_crowbar", 7, 1, { { 25, 2 } } },
    { "Tonfa quick kill", "QK TONFA", "qk_tonfa", 7, 4, { { 15, 1 }, { 45, 1 }, { 81, 1 }, { 123, 2 } } },
    { "Katana quick kill", "QK KATANA", "qk_katana", 7, 2, { { 14, 1 }, { 99, 2 } } },
    { "TV_MD quick kill", "QK TV MD", "qk_tv", 7, 1, { { 43, 2 } } },
};
static const int kEnvKillCount = (int)(sizeof(kEnvKills) / sizeof(kEnvKills[0]));
static int   g_envSoundId[kEnvKillCount], g_envResolved = 0;
static const char* g_lastDeathFx = nullptr;
static DWORD g_lastDeathFxAt = 0;
struct Pulse { DWORD at; int cls; const char* group; };
static Pulse g_pulse[16];

static void ResolveEnvKills()
{
    if (g_envResolved) return;
    typedef int (__cdecl* FoleyId_t)(const char*);
    int n = 0;
    for (int i = 0; i < kEnvKillCount; ++i) {
        int id = -1;
        __try { id = ((FoleyId_t)0x461040)(kEnvKills[i].sound); } __except (1) { id = -1; }
        g_envSoundId[i] = id;
        if (id >= 0) ++n;
    }
    g_envResolved = 1;
    Log("rumble: %d of %d prop / environment quick kills found", n, kEnvKillCount);
}
// true if `sound` starts a prop / environment quick kill (pulses scheduled)
static bool EnvKillSound(int sound)
{
    ResolveEnvKills();
    int pick = -1, candidates = 0;
    bool fresh = g_lastDeathFx && GetTickCount() - g_lastDeathFxAt < 1500;
    for (int i = 0; i < kEnvKillCount; ++i) {
        if (g_envSoundId[i] != sound) continue;
        ++candidates;
        if (pick < 0) pick = i;
        if (fresh && kEnvKills[i].effect[0] && !strcmp(kEnvKills[i].effect, g_lastDeathFx)) { pick = i; break; }
        if (!fresh && !kEnvKills[i].effect[0]) pick = i;               // shared sound, no effect: the one without
    }
    if (pick < 0) return false;
    const EnvKill& k = kEnvKills[pick];
    DWORD now = GetTickCount();
    int q = 0;
    for (int e = 0; e < k.n; ++e) {
        while (q < 16 && g_pulse[q].at) ++q;
        if (q >= 16) break;
        int ms = (int)((k.ev[e][0] - k.sfx) * 1000.0f / g_cfg.qkFrameRate);
        g_pulse[q].at = now + (DWORD)(ms > 0 ? ms : 1);
        g_pulse[q].cls = k.ev[e][1];
        g_pulse[q].group = k.group;
    }
    g_lastDeathFx = nullptr;
    if (g_cfg.logRumble) Log("rumble: %s - %d hit(s) scheduled", k.group, k.n);
    Rumble(kImpactFx[0].lo, kImpactFx[0].hi, kImpactFx[0].ms, k.group);   // light: the grab
    return true;
}
static void UpdateEnvKillPulses()
{
    DWORD now = GetTickCount();
    for (int q = 0; q < 16; ++q) {
        if (!g_pulse[q].at || (LONG)(now - g_pulse[q].at) < 0) continue;
        const RumbleFx& f = kImpactFx[g_pulse[q].cls];
        char why[64]; snprintf(why, sizeof(why), "%s - %s", g_pulse[q].group, f.name);
        Rumble(f.lo, f.hi, g_pulse[q].cls == 2 ? 280 : f.ms, why);
        g_pulse[q].at = 0;
    }
}

// v0.18: death effects of environment kills and prop quick kills. env_kills.tbl gives every kill an
// +EffectDeath (qk_bottle, qk_crowbar, qk_tv, env_kill_jp, env_kill_chipper ...) that the game spawns at
// the kill. Effects are spawned through 0x40E5C0 (effect id first - the muzzle flash uses it too); ids
// come from the game's own name lookup 0x40E440. We watch every call of 0x40E5C0 and rumble heavy for
// these effects.
static const char* kDeathFx[] = {
    "qk_bat", "qk_bottle", "qk_cleaver", "qk_crowbar", "qk_katana", "qk_tonfa", "qk_tv", "qk_wrench",
    "env_kill_bear_trp", "env_kill_grn_cskt", "env_kill_jp", "env_kill_ma_gcci", "env_kill_sacr",
    "env_kill_snake", "env_kill_tiki", "env_kill_trans", "env_kill_truwin", "env_kill_tusk", "env_kill_wzap",
    "env_kill_blwtrch", "env_kill_celldoor", "env_kill_chipper", "env_kill_chrme",
    "env_kill_cskt_slm", "env_kill_d_case", "env_kill_dangle02", "env_kill_drgbt_saw", "env_kill_eel",
    "env_kill_elec_c", "env_kill_ewire02", "env_kill_fireplace", "env_kill_forklift", "env_kill_fryer_dth",
    "env_kill_gate_dth", "env_kill_grndr", "env_kill_heater", "env_kill_jeep", "env_kill_jfan",
    "env_kill_kniferack", "env_kill_m5_spear", "env_kill_mgrind", "env_kill_mtl_chp", "env_kill_nailg",
    "env_kill_prnha", "env_kill_rhino", "env_kill_sausg", "env_kill_semi", "env_kill_shark", "env_kill_stamp",
    "env_kill_steam", "env_kill_turret", "env_kill_window", "env_kill_zoo_curb", "env_zoo_curb_hit",
};
static const int kDeathFxCount = (int)(sizeof(kDeathFx) / sizeof(kDeathFx[0]));
static int g_deathFxId[64], g_deathFxCount = 0, g_deathFxTries = 0, g_effectLogs = 0;

// call a one-argument game function whatever its calling convention (the stack is restored after)
static int CallGame1(DWORD fn, const char* arg)
{
    int r = -1;
    __asm {
        push esi
        mov  esi, esp
        push arg
        call fn
        mov  esp, esi
        pop  esi
        mov  r, eax
    }
    return r;
}
static void ResolveDeathEffects()
{
    if (g_deathFxCount > 0 || g_deathFxTries > 20) return;
    ++g_deathFxTries;
    int n = 0;
    for (int i = 0; i < kDeathFxCount; ++i) {
        int id = -1;
        __try { id = CallGame1(0x40E440, kDeathFx[i]); } __except (1) { id = -1; }
        g_deathFxId[i] = id;
        if (id >= 0) ++n;
    }
    if (n) g_deathFxCount = kDeathFxCount;
    Log("rumble: %d of %d death effects found", n, kDeathFxCount);
}
static void __cdecl OnEffect(int id)
{
    if (!g_cfg.rumble || !g_cfg.rumbleMelee || !g_pad || id < 0) return;
    if (*(volatile int*)kWeaponCount <= 0) return;                    // tables not loaded yet
    ResolveDeathEffects();
    for (int i = 0; i < g_deathFxCount; ++i) {
        if (g_deathFxId[i] != id) continue;
        bool qkFx = false;
        for (int k = 0; k < kEnvKillCount; ++k) if (!strcmp(kEnvKills[k].effect, kDeathFx[i])) { qkFx = true; break; }
        if (qkFx) {                       // spawned at the start of a quick kill: just remember it (v0.19)
            g_lastDeathFx = kDeathFx[i]; g_lastDeathFxAt = GetTickCount();
            if (g_cfg.logRumble && g_effectLogs < 20) { ++g_effectLogs; Log("rumble: effect %s (quick kill start)", kDeathFx[i]); }
            return;
        }
        char why[64]; snprintf(why, sizeof(why), "kill effect %s", kDeathFx[i]);
        Rumble(0.90f, 1.00f, 280, why);
        return;
    }
}
// v0.73 diag: during an interrogation, log every effect the game spawns (id, position, caller) - casket hit blood test
static int g_envFxLogs = 0;
static void __cdecl EnvFxSpawnLog(const DWORD* f)        // f[0] return address, f[1] id, f[2] room, f[3] pos*
{
    __try {
#ifdef EC_RELEASE
        return;                                            // test log - not in the release
#endif
        if (!*(volatile DWORD*)0x7E2DBC || g_envFxLogs >= 80) return;
        ++g_envFxLogs;
        const float* p = (const float*)f[3];
        DWORD pl = *(volatile DWORD*)0x6B70FC;
        float hp = 0; DWORD v = 0;
        if (pl) { DWORD h = *(volatile DWORD*)(pl + 0x878); v = h; }
        Log("interrogation effect: id %d at %.2f %.2f %.2f from %08X (point %d)", (int)f[1], p ? p[0] : 0.f, p ? p[1] : 0.f, p ? p[2] : 0.f, f[0], (int)f[7]);
        (void)hp; (void)v;
    } __except (1) {}
}
static void __cdecl HookOnSpawn(const DWORD* f);
static __declspec(naked) void Hook_SpawnEffect()
{
    __asm {
        pushad
        lea  eax, [esp + 32]
        push eax
        call EnvFxSpawnLog
        add  esp, 4
        lea  eax, [esp + 32]
        push eax
        call HookOnSpawn                // v0.84.2: meat hook blood (victim = the spawn's parent handle)
        add  esp, 4
        mov  eax, [esp + 32 + 4]     // effect id
        push eax
        call OnEffect
        add  esp, 4
        popad
        mov  eax, 0x40E5C0
        jmp  eax
    }
}

// v0.15/v0.16: hits taken. The HUD health bar (0x46A4D0) eases its bar towards the Punisher's health,
// a float at entity +0x288 (v0.15 used +0xD8 - that is the "flash the bar until" time, wrong); the
// player entity is 0x6B70FC (what handle -999 resolves to in 0x4A9460). Health going down between two
// frames = a hit; the bigger the drop, the stronger the rumble. Regeneration is ignored.
static DWORD g_hpEntity = 0;
static float g_hp = 0;
static int   g_hitLogs = 0;
static void UpdateHitRumble()
{
    if (!g_cfg.rumble || !g_cfg.rumbleHits || !g_pad) return;
    __try {
        DWORD e = *(volatile DWORD*)0x6B70FC;
        if (!e) { g_hpEntity = 0; return; }
        float h = *(volatile float*)(e + 0x288);
        if (e != g_hpEntity || !(h == h)) { g_hpEntity = e; g_hp = h; return; }   // new level / player
        float d = g_hp - h;
        g_hp = h;
        if (d >= g_cfg.hitMinimum && d < 100000.0f) {     // (most hits also take a ~0.2 nibble first)
            float k = d / 20.0f;
            if (k < 0.25f) k = 0.25f;
            if (k > 1.0f)  k = 1.0f;
            char why[64]; snprintf(why, sizeof(why), "hit: health %.1f -> %.1f", h + d, h);
            if (g_hitLogs < 30) ++g_hitLogs; else why[0] = 0;
            Rumble(k, k * 0.6f, 110 + (int)(k * 140), why[0] ? why : "hit");
        }
    } __except (1) {}
}

static void __cdecl OnCameraShake(float amount, float seconds)
{
    if (!g_cfg.rumbleShake) return;
    if (!(amount > 0) || !(seconds > 0)) return;
    float s = amount / 0.15f;                          // the LAW's own kick is 0.05 -> about a third
    if (s > 1) s = 1;
    if (s < 0.15f) s = 0.15f;
    int ms = (int)(seconds * 1000.0f);
    if (ms < 80) ms = 80;
    if (ms > 900) ms = 900;
    char why[48]; snprintf(why, sizeof(why), "camera shake %.3f for %.2f s", amount, seconds);
    Rumble(s, s * 0.8f, ms, why);
}
static __declspec(naked) void Hook_CameraShake()
{
    __asm {
        pushad
        mov  eax, [esp + 32 + 8]     // amount
        mov  edx, [esp + 32 + 12]    // duration
        push edx
        push eax
        call OnCameraShake
        add  esp, 8
        popad
        mov  eax, 0x404A90
        jmp  eax
    }
}

// CALL rel32 sites in [lo, hi) that go to target
static int PatchCallsTo(DWORD lo, DWORD hi, DWORD target, void* hook, const char* what)
{
    int n = 0;
    for (DWORD a = lo; a + 5 <= hi; ++a) {
        BYTE* p = (BYTE*)a;
        if (p[0] != 0xE8) continue;
        if (a + 5 + *(LONG*)(p + 1) != target) continue;
        DWORD old; VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old);
        *(LONG*)(p + 1) = (LONG)((DWORD)hook - (a + 5));
        VirtualProtect(p, 5, old, &old);
        ++n;
    }
    Log("hooks: %d %s call(s) hooked", n, what);
    return n;
}

static void InstallRumble()
{
    // every sound (your shots, quick kills, interrogations ... - see Hook_PlaySound)
    PatchCallsTo(0x401000, 0x5EB000, 0x4613B0, (void*)Hook_PlaySound, "sound");
    PatchCallsTo(0x401000, 0x5EB000, 0x404A90, (void*)Hook_CameraShake, "camera shake");
    PatchCallsTo(0x401000, 0x5EB000, 0x461300, (void*)Hook_PlaySound2D, "2D sound");   // v0.17: heartbeat
    PatchCallsTo(0x401000, 0x5EB000, 0x40E5C0, (void*)Hook_SpawnEffect, "effect");     // v0.18: kill effects
    PatchCall(0x4CAA8F, (void*)Hook_QuickKillChooser, 0x4C83F0);   // v0.16: which quick kill was chosen
    PatchCall(0x4CDF87, (void*)Hook_QuickKillChooser, 0x4C83F0);
}

// ---------------------------------------------------------------- v0.12: pop-up boxes and menu footers
// Pop-up boxes (cheat warning, mission complete, OK / CANCEL, "Enter: Continue") are run by 0x477470;
// it calls the box's input handler 0x4768E0 (at 0x477545) only while a box is open and accepting input.
// That handler takes Enter (accept), Esc (cancel) and left/right, but in a level the box did not count as
// a menu, so A sent E instead of Enter. We wrap that call: a box open = menu buttons ([Menu] A=Enter, B=Esc).
static void __cdecl Hook_PopupInput()
{
    static bool logged = false;
    if (!logged) { logged = true; Log("pop-up box seen (A/B work as Enter/Esc while it is open)"); }
    g_lastPopup = GetTickCount();
    ((void (__cdecl*)())0x4768E0)();
}

// Menu footers ("Enter: Select   Esc: Back", built by 0x479170 from key codes) and the "Enter: Continue"
// box use the literal strings "Enter:" (0x5FB770) and "Esc:" (0x5FBB64). We point those code references
// at two buffers of our own and fill them with the pad's icon (the button that sends Enter / Esc in
// [Menu], else in [Buttons]) while a controller is connected, or the original text without one.
static char g_lblEnter[8] = "Enter:", g_lblEsc[8] = "Esc:";
static int PadButtonForVk(int vk)
{
    for (int k = 0; k < P_COUNT; ++k) { int i = kPromptOrder[k];
        if (g_cfg.menuMap[i].kind == T_KEY && g_cfg.menuMap[i].value == vk) return i; }
    for (int k = 0; k < P_COUNT; ++k) { int i = kPromptOrder[k];
        if (g_cfg.menuMap[i].kind == T_NONE && g_cfg.map[i].kind == T_KEY && g_cfg.map[i].value == vk) return i; }
    return -1;
}
static void UpdateFooterLabels()
{
    int style = PromptStyleNow();
    const BYTE* icons = style == ST_PLAYSTATION ? kIconPS : style == ST_DECK ? kIconDeck : kIconXbox;
    int a = PadButtonForVk(VK_RETURN), b = PadButtonForVk(VK_ESCAPE);
    if (style != ST_KEYBOARD && a >= 0 && icons[a]) { g_lblEnter[0] = (char)icons[a]; g_lblEnter[1] = 0; }
    else strcpy(g_lblEnter, "Enter:");
    if (style != ST_KEYBOARD && b >= 0 && icons[b]) { g_lblEsc[0] = (char)icons[b]; g_lblEsc[1] = 0; }
    else strcpy(g_lblEsc, "Esc:");
    // the localized copy of "Enter:" (string table entry 0xC0) used by the "Continue" box
    __try { if (*(volatile DWORD*)0x7EDDC4) *(char* volatile*)0x7EDDC4 = g_lblEnter; } __except (1) {}
}
// replace the 32-bit constant `from` inside the instruction at `site` (searched in its first 12 bytes)
static bool PatchImm(DWORD site, DWORD from, DWORD to)
{
    BYTE* p = (BYTE*)site;
    for (int o = 1; o <= 8; ++o) {
        if (*(DWORD*)(p + o) != from) continue;
        DWORD old; VirtualProtect(p + o, 4, PAGE_EXECUTE_READWRITE, &old);
        *(DWORD*)(p + o) = to;
        VirtualProtect(p + o, 4, old, &old);
        return true;
    }
    Log("footer: no reference at %08X - skipped", site);
    return false;
}
// v0.34: 2004 score display (GameSpy press shots, Nov 2004: plain white "TOTAL:3014 / COMBO:1500 / BODY COUNT:1" in
// the top right, left-aligned, no skull). Retail still has it, stripped: the HUD score function 0x46B300 (cdecl,
// player; called once at 0x46BABB) draws the blood splat + skull (0x510C20 at 0x46B437 / 0x46B489), the score with
// string-table slot 0x7EDB40 ("%.7d", text call 0x46B549), and while a combo runs the combo under it (slots 0x7EDB48
// "%d" / 0x7EDB44 "%dX%d"; calls 0x46B743 animated, 0x46B806, 0x46B832, 0x46B936) and the "+N" points pop-up
// (0x46B9FF). Player fields: +0x1724 combo points, +0x171C multiplier (= kills / 5 + 1), +0x1720 kills in this
// combo = the BODY COUNT (AddScore 0x4BA600 counts, 0x4B8100 banks the combo into the total and resets all three).
// Strings #33 "Combo:%d" / #34 "Kills:%d" survive unused.
// v0.34.1 (user: "doesn't match the beta"): ON = the game still runs the function (timers) but every draw inside it
// is skipped; the plugin draws the three lines itself, left-aligned, block right edge on the score's right edge.
// v0.34.2: full white. v0.34.3: interface font [0x676054] - side by side with every font texture, the 2004 text is
// the hand-drawn interface font (score font = narrow stencil, HUD font = plain).
typedef int(__cdecl* HudText_t)(int, int, const char*, int, DWORD, DWORD);
static bool  g_scoreHudOn = false;               // inside 0x46B300 with the 2004 display on -> its draws are skipped
static int   g_scoreX = 0, g_scoreY = 0, g_scoreW = 0, g_scoreH = 0;
static DWORD g_scoreSx = 0, g_scoreSy = 0;
static char  g_scoreText[32] = "";
static bool  g_scoreSeen = false;
static int __cdecl Hook_ScoreText(int x, int y, const char* text, int font, DWORD sx, DWORD sy)
{
    if (g_scoreHudOn && text) {
        g_scoreX = x; g_scoreY = y; g_scoreSx = sx; g_scoreSy = sy; g_scoreW = g_scoreH = 0;
        __try {
            ((void(__cdecl*)(int*, int*, const char*, int, int))0x5185E0)(&g_scoreW, &g_scoreH, text, (int)strlen(text), font);
            const char* d = text; while (*d && (*d < '0' || *d > '9')) ++d;   // digits of the total
            snprintf(g_scoreText, sizeof(g_scoreText), "%d", atoi(d));
            g_scoreSeen = true;
        } __except (1) {}
        return 0;
    }
    return ((HudText_t)0x46F7C0)(x, y, text, font, sx, sy);
}
static int __cdecl Hook_ScoreHudText(int x, int y, const char* text, int font, DWORD sx, DWORD sy)
{
    if (g_scoreHudOn) return 0;
    return ((HudText_t)0x46F7C0)(x, y, text, font, sx, sy);
}
static int __cdecl Hook_ScoreHudText2(DWORD a, DWORD b, DWORD c, DWORD d, DWORD e, DWORD f)   // 0x51E8E0 (scaled)
{
    if (g_scoreHudOn) return 0;
    return ((int(__cdecl*)(DWORD, DWORD, DWORD, DWORD, DWORD, DWORD))0x51E8E0)(a, b, c, d, e, f);
}
static int __cdecl Hook_ScoreSprite(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7,
                                    DWORD a8, DWORD a9, DWORD a10, DWORD a11, DWORD a12, DWORD a13, DWORD a14)
{
    if (g_scoreHudOn) return 0;
    return HudPic20((int)a1, (int)a2, (int)a3, (int)a4, (int)a5, (int)a6, (int)a7, (int)a8, (int)a9, (int)a10, (int)a11,
                    a12, a13, (int)a14);   // v0.42: HUD size
}
static void PsIdleReticle();                                       // v1.86
static void __cdecl Hook_ScoreHud(int player)
{
    PsIdleReticle();                                               // v1.86: idle slaughter reticle (HUD pass)
    g_scoreHudOn = g_betaComboHud != 0;
    g_scoreSeen = false;
    ((void(__cdecl*)(int))0x46B300)(player);
    bool on = g_scoreHudOn; g_scoreHudOn = false;
    if (!on || !g_scoreSeen || !player) return;
    static int fails = 0;
    __try {
        int combo = *(volatile int*)(player + 0x1724), mult = *(volatile int*)(player + 0x171C);
        int kills = *(volatile int*)(player + 0x1720);
        int font = *(volatile int*)0x676054;   // v0.34.3: interface font = the hand-drawn font of the 2004 shots
        char l[3][48];
        snprintf(l[0], 48, "TOTAL:%s", g_scoreText);
        if (mult >= 2) snprintf(l[1], 48, "COMBO:%d x%d", combo < 0 ? 0 : combo, mult);
        else snprintf(l[1], 48, "COMBO:%d", combo < 0 ? 0 : combo);
        snprintf(l[2], 48, "BODY COUNT:%d", kills < 0 ? 0 : kills);
        typedef void(__cdecl* Measure_t)(int*, int*, const char*, int, int);
        auto W = [&](const char* t) { int w = 0, hh = 0; ((Measure_t)0x5185E0)(&w, &hh, t, (int)strlen(t), font); return w; };
        int h = 0, wMax = 0;
        ((Measure_t)0x5185E0)(&wMax, &h, "BODY COUNT:00 ", 14, font);
        // v0.34.7, measured on the press shots (glyph columns): line pitch = 2.0 x cap height; cap height ~ 0.6 x the
        // font height here (v0.34.5 pitch h * 7/6 matched 1.9 x; v0.34.6 doubled it - wrong)
        int lineH = h > 0 ? h * 6 / 5 : 18;
        int y = g_scoreY - lineH / 2;
        int xs[3];
        int xCombo = g_scoreX + g_scoreW - W("COMBO:0000");
        if (g_betaComboHud == 1) {
            // 2004 misaligned, by letters: the T of TOTAL centred over the first O of COMBO; the C of COUNT starts
            // half an O-width left of that O (shots: O 69-79 / 70-79, T 72-78, C 64-72 / 66-71)
            int oLeft = xCombo + W("C"), wO = W("O"), wT = W("T");
            xs[1] = xCombo;
            xs[0] = oLeft + (wO - wT) / 2;
            xs[2] = oLeft - wO / 2 - W("BODY ");
        } else {
            xs[0] = xs[1] = xs[2] = g_scoreX + g_scoreW - wMax;
        }
        BYTE a = 255;   // v0.34.2: full white like 2004 (the HUD fade byte made it grey)
        if (g_betaComboSplash) {
            // v0.34.6: the faint grey smoke the retail HUD has behind the weapon / ammo counter = meters_weaponM.tga
            // (loaded at 0x46BB52, stored in [0x61FBE0]; S / L in [0x61FBDC] / [0x61FBD8]). v0.34.5 used the black
            // ink bar display_background.tga ([0x61FBD0], message boxes). Same sprite call / space as the score splat
            // (0x510C20, scale [0x6766D4] / [0x6766D8]).
            int tex = *(volatile int*)0x61FBE0;
            if (tex > 0) {
                int left = xs[0], right = 0;
                for (int i = 0; i < 3; ++i) {
                    int lw = 0, lh = 0;
                    ((Measure_t)0x5185E0)(&lw, &lh, l[i], (int)strlen(l[i]), font);
                    if (xs[i] < left) left = xs[i];
                    if (xs[i] + lw > right) right = xs[i] + lw;
                }
                int padX = lineH, padY = lineH / 2;
                int tw = 0, th = 0;
                ((void(__cdecl*)(int, int*, int*))0x50BEB0)(tex, &tw, &th);
                ((void(__cdecl*)(int, int, int, int))0x510B60)(255, 255, 255, 255);
                HudPic20(
                    tex, left - padX, y - padY, (right - left) + 2 * padX, 3 * lineH + 2 * padY, 0, 0, tw, th, 0, 0,
                    *(volatile DWORD*)0x6766D4, *(volatile DWORD*)0x6766D8, 0);
            }
        }
        for (int i = 0; i < 3; ++i) {
            ((void(__cdecl*)(int, int, int, int))0x510B60)(255, 255, 255, a);
            ((HudText_t)0x46F7C0)(xs[i], y + i * lineH, l[i], font, g_scoreSx, g_scoreSy);
        }
    } __except (1) { if (fails++ < 3) Log("combo hud: draw failed (exception)"); }
}
// v0.35: weapon add-ons. 0x5053F0 (weapon given to an entity) checks the owner's upgrades and calls the attach
// function 0x4FDD50 (cdecl weapon, add-on id: 0 Scope, 1 Silencer, 2 Grenade Launcher, 3 Extended Magazine; returns
// al = attached) at 0x5054BD / D7 / F1 / 0x50550B; 0x4D11DF / 0x4D11FF attach silencer / magazine in a special case.
// A weapon instance: +8 weapon type, +0x34..+0x3C three add-on slots (-1 = empty). Weapon table 0x8017C8, 0x1D0 per
// weapon (name first), +0x6C = HUD icon texture. Only the player owns upgrades, so an M16 that gets the launcher here
// is the player's.
typedef int(__cdecl* Attach_t)(DWORD, int);
static bool g_m16HasGL = false;
static int  g_m16Index = -2;
static int M16Index()
{
    if (g_m16Index != -2) return g_m16Index;
    g_m16Index = -1;
    __try {
        for (int i = 0; i < 27; ++i)
            if (!_stricmp((const char*)(0x8017C8 + i * 0x1D0), "Colt M16A4")) { g_m16Index = i; break; }
    } __except (1) {}
    Log("weapons: Colt M16A4 = weapon %d", g_m16Index);
    return g_m16Index;
}
static int __cdecl Hook_Attach(DWORD weapon, int mod)
{
    bool allow = mod < 0 || mod > 3 || g_modAllow[mod];
    int type = -1;
    __try { if (weapon) type = *(volatile int*)(weapon + 8); } __except (1) {}
    if (mod == 2 && type >= 0 && type == M16Index()) g_m16HasGL = allow;
    if (!allow) {
        static int n = 0;
        if (n++ < 20) Log("weapons: add-on %d not attached to weapon type %d (switched off)", mod, type);
        return 0;
    }
    return ((Attach_t)0x4FDD50)(weapon, mod);
}
typedef int(__cdecl* Sprite_t)(int, int, int, DWORD, DWORD);
static bool H04Icon(int tex, int x, int y);   // v0.53 2004 HUD
static int __cdecl Hook_HudWeaponIcon(int tex, int x, int y, DWORD sx, DWORD sy)
{
    if (H04Icon(tex, x, y)) return 0;      // v0.53: 2004 HUD weapon icon
    // v0.36: draws ws_m16_gl.tga (the HUD-style M16 + M203 rebuilt from the 2004 beta HUD; added to mini.vpp
    // always_loaded.ceg by the HUD icons build) instead of ws_m16 when the player's M16 carries the launcher.
    // Same size as ws_m16 (95x33) -> same position / scale. Missing texture (retail mini.vpp) -> normal icon.
    if (g_hudM16GL && g_m16HasGL) {
        static int glTex = -2;
        __try {
            int m = M16Index();
            if (m >= 0 && tex == *(volatile int*)(0x801834 + m * 0x1D0)) {
                if (glTex == -2) {
                    glTex = ((int (__cdecl*)(const char*, int))0x50C750)("ws_m16_gl.tga", -1);
                    Log("weapons: ws_m16_gl.tga texture %d (needs the HUD icons mini.vpp)", glTex);
                }
                if (glTex >= 0) return HudPic80(glTex, x, y, sx, sy);
            }
        } __except (1) {}
    }
    return HudPic80(tex, x, y, sx, sy);
}
typedef int(__cdecl* PickupMsg_t)(DWORD, DWORD, DWORD, DWORD, int, DWORD, DWORD);
static int __cdecl Hook_PickupCard(DWORD text, DWORD a1, DWORD a2, DWORD a3, int tex, DWORD a5, DWORD a6)
{
    // v0.37.1: the ammo / weapon pickup card ("+30 ROUNDS" + weapon picture) = 0x4682D0(text, .., .., -1, icon, 0, -1),
    // icon = weapon table +0x6C (ws_m16 for the M16). Same swap as the HUD icon: M16 with the launcher -> ws_m16_gl.
    if (g_hudM16GL && g_m16HasGL) {
        __try {
            int m = M16Index();
            if (m >= 0 && tex == *(volatile int*)(0x801834 + m * 0x1D0)) {
                int gl = ((int (__cdecl*)(const char*, int))0x50C750)("ws_m16_gl.tga", -1);
                if (gl >= 0) tex = gl;
            }
        } __except (1) {}
    }
    return ((PickupMsg_t)0x4682D0)(text, a1, a2, a3, tex, a5, a6);
}
// v0.38: enemy lifebar (HS_LifeBar.tga, handle [0x61FBB4], loaded at 0x469794). Drawn by 0x510BE0 (call 0x46A276)
// and 0x5131B0 (world billboard, call 0x46A4C0), texture = first argument. With [Beta] Lifebar2004 on, the texture
// becomes hs_lifebar_2004.tga (same 8x64 size, added to mini.vpp by the HUD icons build).
static int __cdecl LifebarTex(int tex)
{
    if (!g_betaLifebar) return tex;
    static int t2004 = -2;
    __try {
        if (tex != *(volatile int*)0x61FBB4) return tex;
        if (t2004 == -2) {
            t2004 = ((int (__cdecl*)(const char*, int))0x50C750)("hs_lifebar_2004.tga", -1);
            Log("beta: hs_lifebar_2004.tga texture %d (needs the HUD icons mini.vpp)", t2004);
        }
        if (t2004 >= 0) return t2004;
    } __except (1) {}
    return tex;
}
static DWORD g_lifeTgtA = (DWORD)HudQuad, g_lifeTgtB = 0x5131B0;   // v0.42: 2D bar through the HUD size
static __declspec(naked) void Hook_LifebarA()
{
    __asm {
        push ecx
        push edx
        push dword ptr [esp + 12]
        call LifebarTex
        add esp, 4
        pop edx
        pop ecx
        mov dword ptr [esp + 4], eax
        jmp dword ptr [g_lifeTgtA]
    }
}
// v0.38.4: free enemy's bar = world quad 0x5131B0(tex, &pos, &axes, halfWidth 0.05, halfLength, c1, c2, &colour)
// (8 args): corners = pos +- axes[0..2]*halfWidth +- axes[3..5]*halfLength (caller esi = the enemy; frame HS_Bkgrnd
// at call 0x46A41D with halfLength 0.3, bar at 0x46A4C0 with halfLength 0.3 * health). Retail: long side = row 1 =
// across the screen, over the head. 2004 style ([Beta] Lifebar2004):
//  - frame: rows 0 / 1 swapped (long side upright), anchored beside the body (H + row1dir*LifebarSide, - LifebarDrop);
//  - bar (v0.38.5): solid retail-red fill from the bottom up to the health level + the notch overlay
//    hs_lifeseg_2004.tga over the full length (never resized) -> notches stay put, the colour drains from the top.
// The held hostage (state 0x13) keeps the game's placement and the striped texture.
static const int kLbSegs = 14;
static float g_lbSide = -0.45f, g_lbDrop = 0.5f;
static float s_lbPos[3], s_lbAxes[12], s_lbHalf = 0.3f;
static int s_lbEnt = 0;
typedef void(__cdecl* WorldQuad_t)(int, const float*, const float*, float, float, DWORD, DWORD, DWORD);
static int __cdecl LifebarWorld(DWORD* a, int ent, int slot)
{
    a[0] = (DWORD)LifebarTex((int)a[0]);
    if (!g_betaLifebar || !ent) return 0;
    __try {
        if (*(volatile int*)(ent + 0x268) == 0x13) return 0;
        const float* P = (const float*)a[1];
        const float* X = (const float*)a[2];
        if (slot == 0) {
            float* nx = s_lbAxes;
            for (int i = 0; i < 12; ++i) nx[i] = X[i];
            const float* A = X;            // row 0: short side
            const float* B = X + 3;        // row 1: long side (across the screen)
            float bb = B[0] * B[0] + B[1] * B[1] + B[2] * B[2];
            if (bb < 1e-8f) return 0;
            float bl = sqrtf(bb);
            float H[3] = { *(volatile float*)(ent + 0x1C), *(volatile float*)(ent + 0x20) + *(volatile float*)(ent + 0x6FC),
                           *(volatile float*)(ent + 0x24) };
            for (int i = 0; i < 3; ++i) s_lbPos[i] = H[i] + B[i] / bl * g_lbSide;
            s_lbPos[1] -= g_lbDrop;
            for (int i = 0; i < 3; ++i) { nx[i] = B[i]; nx[3 + i] = A[i]; }
            s_lbHalf = *(float*)&a[4];
            s_lbEnt = ent;
            a[1] = (DWORD)s_lbPos;
            a[2] = (DWORD)nx;
            return 0;
        }
        // slot 1 = the health part: fixed segments
        if (s_lbEnt != ent || s_lbHalf <= 0.0f) return 0;
        static int seg = -2;
        if (seg == -2) {
            seg = ((int (__cdecl*)(const char*, int))0x50C750)("hs_lifeseg_2004.tga", -1);
            Log("beta: hs_lifeseg_2004.tga texture %d (needs the HUD icons mini.vpp)", seg);
        }
        if (seg < 0) return 0;
        float frac = *(float*)&a[4] / 0.3f;
        if (frac < 0.0f) frac = 0.0f;
        if (frac > 1.0f) frac = 1.0f;
        const float* U = s_lbAxes + 3;     // long side, now upright
        float up = U[1] >= 0.0f ? 1.0f : -1.0f;
        float hw = *(float*)&a[3];
        // v0.38.5: 1) solid fill (retail HS_LifeBar red) from the bottom up to the health level - one plain colour,
        // so shrinking it does not squash anything; 2) the notch overlay (hs_lifeseg_2004) over the full length,
        // never resized, so the notches stay put while the colour drains.
        if (frac > 0.0f) {
            float fh = s_lbHalf * frac;
            float t = -s_lbHalf + fh;
            float fp[3];
            for (int i = 0; i < 3; ++i) fp[i] = s_lbPos[i] + U[i] * up * t;
            static int fill = -2;          // v0.38.6: salmon 2004 fill, retail red if missing
            if (fill == -2) {
                fill = ((int (__cdecl*)(const char*, int))0x50C750)("hs_lifefill_2004.tga", -1);
                Log("beta: hs_lifefill_2004.tga texture %d (needs the HUD icons mini.vpp)", fill);
            }
            ((WorldQuad_t)0x5131B0)(fill >= 0 ? fill : *(volatile int*)0x61FBB4, fp, s_lbAxes, hw, fh, a[5], a[6], a[7]);
        }
        ((WorldQuad_t)0x5131B0)(seg, s_lbPos, s_lbAxes, hw, s_lbHalf, a[5], a[6], a[7]);
        return 1;                          // the game's own (squashing) bar is not drawn
    } __except (1) {}
    return 0;
}
static __declspec(naked) void Hook_LifebarFrame()
{
    __asm {
        push ecx
        push edx
        push 0
        push esi
        lea eax, [esp + 20]
        push eax
        call LifebarWorld
        add esp, 12
        pop edx
        pop ecx
        jmp dword ptr [g_lifeTgtB]
    }
}
static __declspec(naked) void Hook_LifebarB()
{
    __asm {
        push ecx
        push edx
        push 1
        push esi
        lea eax, [esp + 20]
        push eax
        call LifebarWorld
        add esp, 12
        pop edx
        pop ecx
        test eax, eax
        jnz skip
        jmp dword ptr [g_lifeTgtB]
    skip:
        ret
    }
}
static int __cdecl Hook_HostageIcon(int tex, int x, int y, DWORD sx, DWORD sy)
{
    // v0.37: the hostage (human shield) HUD icon - its only draw is this sprite call (texture handle [0x61FBFC] =
    // ws_human_shield.tga, loaded at 0x46BC12). With [Beta] TargetHostageIcon on it draws ws_target_cutout.tga
    // (the 2004 target cutout, added to mini.vpp always_loaded.ceg by the HUD icons build, same 63x52 size).
    if (g_betaTargetIcon) {
        static int tTex = -2;
        __try {
            if (tex == *(volatile int*)0x61FBFC) {
                if (tTex == -2) {
                    tTex = ((int (__cdecl*)(const char*, int))0x50C750)("ws_target_cutout.tga", -1);
                    Log("beta: ws_target_cutout.tga texture %d (needs the HUD icons mini.vpp)", tTex);
                }
                if (tTex >= 0) return HudPic80(tTex, x, y, sx, sy);
            }
        } __except (1) {}
    }
    return HudPic80(tex, x, y, sx, sy);
}
// v0.38.2: crash guard for the physics compound-shape walk at 0x5792C8..0x57932E (known crash 0x5792F3 / 0x5792F7:
// the child returned by vtable +0x34 is NULL or freed memory - long-lived gib pieces outlive what they touch; the zoo
// hits it). At 0x5792EB the child is checked: readable, vtable inside pun.exe .rdata, vtable +0x14 inside .text.
// A bad child is skipped (jump to 0x579321 = next child) instead of crashing.
static int g_ccSkips = 0;
static int __cdecl ValidShapeChild(DWORD p)
{
    __try {
        if (p < 0x10000) return 0;
        DWORD vt = *(volatile DWORD*)p;
        if (vt < 0x5F5000 || vt >= 0x61E000) return 0;
        DWORD fn = *(volatile DWORD*)(vt + 0x14);
        if (fn < 0x401000 || fn >= 0x5F5000) return 0;
        return 1;
    } __except (1) { return 0; }
}
static void __cdecl LogShapeSkip(DWORD p)
{
    if (g_ccSkips++ < 20) Log("crash guard: bad physics shape child %08X skipped (0x5792F3 crash avoided, %d so far)", p, g_ccSkips);
}
static DWORD g_ccOk = 0x5792F3, g_ccNext = 0x579321;
static __declspec(naked) void Hook_CompoundChild()
{
    __asm {
        mov dword ptr [esp + 0x10], eax
        mov dword ptr [esp + 0x14], edi
        push eax
        push ecx
        push edx
        push eax
        call ValidShapeChild
        add esp, 4
        test eax, eax
        pop edx
        pop ecx
        pop eax
        jz bad
        jmp dword ptr [g_ccOk]
    bad:
        push eax
        push ecx
        push edx
        push eax
        call LogShapeSkip
        add esp, 4
        pop edx
        pop ecx
        pop eax
        jmp dword ptr [g_ccNext]
    }
}
static void InstallShapeGuard()
{
    static const BYTE expect[8] = { 0x89, 0x44, 0x24, 0x10, 0x89, 0x7C, 0x24, 0x14 };
    BYTE* p = (BYTE*)0x5792EB;
    if (memcmp(p, expect, 8) != 0) { Log("crash guard: bytes at 005792EB not as expected - skipped"); return; }
    DWORD old; VirtualProtect(p, 8, PAGE_EXECUTE_READWRITE, &old);
    p[0] = 0xE9; *(LONG*)(p + 1) = (LONG)((DWORD)Hook_CompoundChild - (0x5792EB + 5));
    p[5] = 0x90; p[6] = 0x90; p[7] = 0x90;
    VirtualProtect(p, 8, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 8);
    Log("crash guard: physics shape walk at 005792EB guarded");
}
// v1.161 (Deck crash, Grand Nixon Island, right after a human-shield grab: 004D8E97 read [0+0xCC]): retail bug in the
// player's kill / interrogation animation-trigger code (function around 0x4D8C80, ebx = the actor). When no interrogation
// is running ([0x7E2DBC] = 0, test at 0x4D8C97 -> 0x4D8E43) the trigger checks still go on, and the triggers at 0x4D8E4A
// ([0x61F130]) and 0x4D8E79 ([0x61F134]) then read the interrogation record without a null check. Guard both: no record
// -> skip that trigger's block (to 0x4D8E79 / 0x4D92C8, where the next trigger check starts).
static const DWORD kIgA_Ok = 0x4D8E68, kIgA_Skip = 0x4D8E79, kIgB_Ok = 0x4D8E9E, kIgB_Skip = 0x4D92C8;
__declspec(naked) static void IgGuardA()   // at 0x4D8E60: mov eax,[0x7E2DBC]; mov ecx,[eax+0x54]
{
    __asm {
        mov  eax, dword ptr ds:[0x7E2DBC]
        test eax, eax
        jz   skip
        mov  ecx, dword ptr [eax + 0x54]
        jmp  dword ptr [kIgA_Ok]
    skip:
        jmp  dword ptr [kIgA_Skip]
    }
}
__declspec(naked) static void IgGuardB()   // at 0x4D8E92: mov eax,[0x7E2DBC]; test byte [eax+0xCC],0x10 (then je 0x4D92BA)
{
    __asm {
        mov  eax, dword ptr ds:[0x7E2DBC]
        test eax, eax
        jz   skip
        test byte ptr [eax + 0xCC], 0x10
        jmp  dword ptr [kIgB_Ok]          // 0x4D8E9E = the je that follows reads these flags
    skip:
        jmp  dword ptr [kIgB_Skip]
    }
}
static void InstallInterrogationNullGuard()
{
    static const BYTE a[8] = { 0xA1, 0xBC, 0x2D, 0x7E, 0x00, 0x8B, 0x48, 0x54 };
    static const BYTE b[12] = { 0xA1, 0xBC, 0x2D, 0x7E, 0x00, 0xF6, 0x80, 0xCC, 0x00, 0x00, 0x00, 0x10 };
    if (memcmp((void*)0x4D8E60, a, 8) || memcmp((void*)0x4D8E92, b, 12)) { Log("crash guard: bytes at 004D8E60 / 004D8E92 not as expected - skipped"); return; }
    PatchJmpOrCall(0x4D8E60, 0xE9, (void*)IgGuardA, 8);
    PatchJmpOrCall(0x4D8E92, 0xE9, (void*)IgGuardB, 12);
    Log("crash guard: kill-animation triggers without an interrogation (004D8E60 / 004D8E92) guarded");
}
// ---------------------------------------------------------------- v0.53: 2004 HUD ([Beta] Hud2004)
// The HUD of Josh Nizzi's 2004 PS2 dev grabs: cracked skull, slate-blue health bar + grey bar in metal frames,
// sketchy corner brackets round the weapon, the 2004 M16 (+ M203) / grey-grunge weapon icons, 7-segment clip number
// + small RESERVE number. Positions measured from the grabs (640x480) and placed RELATIVE to the retail HUD pieces, so
// the hud.tbl resolution blocks, HUD size, the second gun box and the weapon-switch slide all still apply.
// Retail pieces are skipped at their draw calls; the 2004 textures (hud2004_*, ws_*_2004) come from the 2004 HUD
// mini.vpp (tools\5 Cut hunt\build_hud2004.py). Missing textures -> the retail HUD draws as before.
// Values: health = entity +0x288 / +0x4A0, slaughter = record +0x168C / [0x666E98], reserve = 0x4FDF40(entity, type).
static int  g_hud2004 = 0;        // [Beta] Hud2004: early dev HUD health + slaughter cluster
static int  g_hud2004Wep = 0;     // v0.57: [Beta] Hud2004Weapons: early dev HUD weapon box (brackets, icons, ammo)
static BYTE g_skipOnce = 0;                    // one game text call to hide (read by Hook_TextWatch)
static int  g_h04Skull = -2, g_h04Frame = -2, g_h04Blue = -2, g_h04Grey = -2, g_h04Brk = -2, g_h04M16 = -2, g_h04M16GL = -2, g_h04Red = -1;
static int  g_h04Orig[19], g_h04New[19];
static int  g_h04BoxX = -99999, g_h04BoxY = -99999;   // the weapon box being drawn (set by the frame hook)
static int  g_h04Font = -2;
static const char* kH04Weapons[19] = { "357", "ak103", "colt", "deserteagle", "flamethrower", "glauncher", "hunter",
    "law", "m16", "m60", "mac10", "mp5", "oa93", "p90", "python", "remington870", "sniper", "usas12", "xm29" };
static int H04Find(const char* n)
{
    int t = -1;
    __try { t = ((int (__cdecl*)(const char*))0x50BE30)(n); } __except (1) { t = -1; }
    return t;
}
static bool H04Ready()
{
    if ((!g_hud2004 && !g_hud2004Wep) || g_enhOpen || g_photo) return false;
    if (g_h04Skull == -2) {
        g_h04Skull = H04Find("hud2004_skull.tga"); g_h04Frame = H04Find("hud2004_frame.tga");
        g_h04Blue = H04Find("hud2004_blue.tga"); g_h04Grey = H04Find("hud2004_grey.tga");
        g_h04Brk = H04Find("hud2004_brackets.tga"); g_h04Red = H04Find("hud2004_red.tga"); g_h04M16 = H04Find("ws_m16_2004.tga"); g_h04M16GL = H04Find("ws_m16_gl_2004.tga");
        char n[48];
        for (int i = 0; i < 19; ++i) {
            snprintf(n, sizeof(n), "ws_%s.tga", kH04Weapons[i]); g_h04Orig[i] = H04Find(n);
            snprintf(n, sizeof(n), "w4_%s.tga", kH04Weapons[i]); g_h04New[i] = H04Find(n);   // v0.54.1: names <= 23 chars (longer = start-up crash)
        }
        Log("2004 hud: textures skull %d frame %d blue %d grey %d brackets %d m16 %d / %d%s", g_h04Skull, g_h04Frame,
            g_h04Blue, g_h04Grey, g_h04Brk, g_h04M16, g_h04M16GL,
            (g_h04Skull < 0 || g_h04Frame < 0) ? " - NOT INSTALLED (needs the 2004 HUD mini.vpp), retail HUD stays" : "");
    }
    return g_h04Skull >= 0 && g_h04Frame >= 0 && g_h04Blue >= 0 && g_h04Grey >= 0 && g_h04Brk >= 0;
}
static bool H04Health()  { return g_hud2004 && H04Ready(); }      // v0.57: health / slaughter half on
static bool H04Weapons() { return g_hud2004Wep && H04Ready(); }   // v0.57: weapon box half on
static void H04Colour(int r, int g, int b)
{
    int a = *(volatile BYTE*)0x7367AB;
    ((void (__cdecl*)(int, int, int, int))0x510B60)(r, g, b, a);
}
// draw texture tex (2x supersampled) at x, y with the given on-screen size, optionally only the left part (frac)
static void H04Draw(int tex, int x, int y, int w, int h, float frac = 1.0f)
{
    if (tex < 0 || w <= 0 || h <= 0) return;
    int tw = 0, th = 0;
    __try { ((void (__cdecl*)(int, int*, int*))0x50BEB0)(tex, &tw, &th); } __except (1) { return; }
    if (tw <= 0 || th <= 0) return;
    if (frac < 1.0f) {
        if (frac <= 0.0f) return;
        int fw = (int)(w * frac + 0.5f); if (fw < 1) return;
        HudPic20(tex, x, y, fw, h, 0, 0, (int)(tw * frac + 0.5f), th, 0, 0, *(volatile DWORD*)0x6766D4, *(volatile DWORD*)0x6766D8, 0);
        return;
    }
    HudPic20(tex, x, y, w, h, 0, 0, tw, th, 0, 0, *(volatile DWORD*)0x6766D4, *(volatile DWORD*)0x6766D8, 0);
}
// health cluster, drawn in place of meters_bg (bx, by = the retail cluster background position)
static int __cdecl Hook_H04MetersBg(int tex, int x, int y, DWORD sx, DWORD sy)
{
    if (!H04Health()) return HudPic80(tex, x, y, sx, sy);
    __try {
        float hp = 1.0f, sl = 0.0f;
        DWORD ent = *(volatile DWORD*)0x6B70FC, rec = *(volatile DWORD*)0x7CF804;
        if (ent) { float h = *(volatile float*)(ent + 0x288), m = *(volatile float*)(ent + 0x4A0); hp = m > 0 ? h / m : 0; }
        if (rec) { float m = *(volatile float*)0x666E98; sl = m > 0 ? *(volatile float*)(rec + 0x168C) / m : 0; }
        if (hp < 0) hp = 0; if (hp > 1) hp = 1; if (sl < 0) sl = 0; if (sl > 1) sl = 1;
        // v0.55: every piece taken from the dev grabs, placed where it is in them, relative to the retail background
        // (27, 370 at 640x480): faint frame lines +29,+57 (137 x 31), blue +29,+61 (134 x 14), solid grey bar
        // +29,+79 (134 x 6) with the slaughter amount in the final game's red (hud2004_red = health.vbm frame) over it,
        // skull -11,+4 (59 x 85)
        H04Colour(255, 255, 255);
        H04Draw(g_h04Blue, x + 29, y + 61, 134, 14, hp);
        H04Draw(g_h04Grey, x + 29, y + 79, 134, 6);
        if (g_h04Red >= 0) H04Draw(g_h04Red, x + 29, y + 79, 134, 6, sl);
        H04Draw(g_h04Frame, x + 29, y + 57, 137, 31);
        if (hp < 0.25f) {                      // low health: the skull pulses red like the retail one
            float p = 0.5f + 0.5f * sinf(GetTickCount() * 0.008f);
            H04Colour(255, (int)(255 - 170 * p), (int)(255 - 170 * p));
        }
        H04Draw(g_h04Skull, x - 11, y + 4, 59, 85);
        H04Colour(255, 255, 255);
    } __except (1) {}
    return 0;
}
static int __cdecl Hook_H04Skip80(int tex, int x, int y, DWORD sx, DWORD sy)
{
    if (H04Health()) return 0;
    return HudPic80(tex, x, y, sx, sy);
}
static int __cdecl Hook_H04SkipReserve(int tex, int x, int y, DWORD sx, DWORD sy)   // v0.57: reserve bar = weapon half
{
    if (H04Weapons()) return 0;
    return HudPic80(tex, x, y, sx, sy);
}
static int __cdecl Hook_H04Skip20(int tex, int x, int y, int w, int h, int u0, int v0, int u1, int v1, int fx, int fy,
                                  DWORD a, DWORD b, int z)
{
    if (H04Health()) return 0;
    return HudPic20(tex, x, y, w, h, u0, v0, u1, v1, fx, fy, a, b, z);
}
// weapon box frame -> sketch brackets (box x, y = the retail box position incl. slide)
static bool  g_h04FrameSeen = false;   // v0.54.5: the frame hook ran for the box whose icon comes next
static bool  g_h04BoxHidden = false;   // v1.123: the frame hook hid this box (weapon switch) - its icon hides too
static DWORD g_h04DualAt = 0;          // v0.54.5: last time a SECOND, different box was drawn (= dual wield)
static int   g_h04LastFrameX = -99999; static DWORD g_h04LastFrameT = 0;
// v1.121 (user, Deck 1.120 screens 13:47: brackets + numbers without the gun "in between animations"): a weapon
// switch calls 0x46BD70(hand, weapon, ...) = flag 8 in [0x739E80 + hand * 4] + a 200 ms timer; while it is set the box
// function 0x46C210 skips the GUN picture only (0x46C484 test 8) and still draws the frame + numbers. Retail = a full
// box with no gun for a moment; with the 2004 brackets it looked broken -> the brackets and numbers hide with the gun.
// The flag pointer is the box function's local [esp + 0x18] (S = its esp at the frame draw / the text draw).
static bool H04Switching(const DWORD* S)
{
    // v1.123 (Deck 1.122 screen 14:12: switching away from dual Mac 10s, the other hand's box still showed its gun):
    // either hand switching hides both boxes
    __try {
        DWORD p = S[6];
        if (p < 0x739E80 || p >= 0x739E88) return false;
        return ((*(volatile DWORD*)0x739E80 | *(volatile DWORD*)0x739E84) & 8) != 0;
    } __except (1) { return false; }
}
static int __cdecl Hook_H04WeaponFrame(int tex, int x, int y, DWORD sx, DWORD sy)
{
    if (!H04Weapons()) { g_h04BoxX = -99999; return HudPic80(tex, x, y, sx, sy); }
    {
        const DWORD* A = (const DWORD*)_AddressOfReturnAddress();
        if (A[0] == 0x46C400 && H04Switching(A + 6)) { g_h04FrameSeen = false; g_h04BoxHidden = true; return 0; }   // v1.121 / v1.123
    }
    DWORD now = GetTickCount();
    if (g_h04LastFrameX != -99999 && x != g_h04LastFrameX && now - g_h04LastFrameT < 60) g_h04DualAt = now;
    g_h04LastFrameX = x; g_h04LastFrameT = now;
    g_h04BoxX = x; g_h04BoxY = y; g_h04FrameSeen = true; g_h04BoxHidden = false;
    H04Colour(255, 255, 255);
    H04Draw(g_h04Brk, x + 20, y + 23, 127, 62);     // v0.55: the dev brackets, grab 505,399 - 632,461 (box 485,376)
    return 0;
}
static bool H04Handgun(int tex)       // v0.55: .357, Colt, Desert Eagle, Python
{
    static const int idx[4] = { 0, 2, 3, 14 };
    for (int i : idx) if (g_h04Orig[i] >= 0 && g_h04Orig[i] == tex) return true;
    return false;
}
static int H04NewFor(int tex, bool* isM16)
{
    *isM16 = false;
    int m = M16Index();
    if (m >= 0 && tex == *(volatile int*)(0x801834 + m * 0x1D0)) { *isM16 = true; return g_m16HasGL ? g_h04M16GL : g_h04M16; }
    for (int i = 0; i < 19; ++i) if (g_h04Orig[i] >= 0 && g_h04Orig[i] == tex) return g_h04New[i];
    return -1;
}
// v0.54.5: the small holstered-weapon picture (0x46BDE0, half size, one per hand) - hidden with the 2004 HUD
// (the 2004 grabs show one weapon only; it was also the retail picture that flashed during a weapon switch)
static int __cdecl Hook_H04SmallIcon(int tex, int x, int y, int w, int h, int u0, int v0, int u1, int v1, int fx, int fy,
                                     DWORD a, DWORD b, int z)
{
    bool m16 = false;
    if (H04Weapons() && H04NewFor(tex, &m16) >= 0) return 0;   // weapon pictures only
    return HudPic20(tex, x, y, w, h, u0, v0, u1, v1, fx, fy, a, b, z);
}
// weapon icon (called by Hook_HudWeaponIcon): true = drawn here
static bool H04Icon(int tex, int x, int y)
{
    bool frame = g_h04FrameSeen; g_h04FrameSeen = false;
    bool hid = g_h04BoxHidden; g_h04BoxHidden = false;
    if (hid && H04Weapons()) return true;      // v1.123: this box is hidden while switching - no gun either
    if (!H04Weapons() || g_h04BoxX == -99999) return false;
    bool m16 = false;
    int nt = H04NewFor(tex, &m16);
    if (nt < 0) return false;
    int tw = 0, th = 0;
    __try { ((void (__cdecl*)(int, int*, int*))0x50BEB0)(nt, &tw, &th); } __except (1) { return false; }
    if (tw <= 0 || th <= 0) return false;
    float w = tw * 0.5f, h = th * 0.5f;                // 2x textures
    H04Colour(255, 255, 255);
    if (!frame) {
        // v0.54.5: no frame = the pickup preview (the weapon on the floor, drawn above the box): the 2004 picture at
        // the game's own place and the retail picture's size, so it lines up like the retail icons
        int ow = 0, oh = 0;
        __try { ((void (__cdecl*)(int, int*, int*))0x50BEB0)(tex, &ow, &oh); } __except (1) { return false; }
        if (ow <= 0 || oh <= 0) return false;
        float k = fminf(ow / w, oh / h);
        int dw = (int)(w * k), dh = (int)(h * k);
        H04Draw(nt, x + ow - dw, y + (oh - dh) / 2, dw, dh);
        return true;
    }
    // the box (the slide while switching is vertical - the 2004 picture just stays in place)
    int bx = x - *(volatile int*)0x736650, by = g_h04BoxY;
    if (bx != g_h04BoxX) return false;
    bool dual = GetTickCount() - g_h04DualAt < 500;
    if (m16 && !dual) H04Draw(nt, bx + 4, by + 31, 135, 40);   // v0.55: the dev M16 where it is in the grab
    else if (H04Handgun(tex)) {
        // v0.55: handguns centred between the brackets, max 70 x 30
        float k = fminf(70.0f / w, 30.0f / h);
        int dw = (int)(w * k), dh = (int)(h * k);
        H04Draw(nt, bx + 84 - dw / 2, by + 47 - dh / 2, dw, dh);
    }
    else {
        // inside the brackets (x +22 .. +146): max 118 x 34, centred on the gun line
        // v1.119: centred between the brackets (was right-aligned: short guns like the Mac 10 / USAS-12 sat against
        // the right bracket; long guns fill the box, so they stay where they were)
        float k = fminf(118.0f / w, 34.0f / h);
        int dw = (int)(w * k), dh = (int)(h * k);
        H04Draw(nt, bx + 84 - dw / 2, by + 47 - dh / 2, dw, dh);
    }
    // brackets again ON TOP of the gun, as in the 2004 grabs
    H04Draw(g_h04Brk, g_h04BoxX + 20, g_h04BoxY + 23, 127, 62);
    return true;
}
// one text in the 7-segment font at height hgt, with a thin dark edge (readable over the light gun)
static void H04Text(int x, int y, const char* s, int font, float hgt, DWORD sx, DWORD sy)
{
    int fh = 0;
    __try { fh = ((int (__cdecl*)(int))0x5185B0)(font); } __except (1) { fh = 0; }
    if (fh <= 0) fh = 14;
    float k = hgt / fh;
    if (g_hudScaling) {
        int w = 0, h = 0;
        __try { ((void (__cdecl*)(int*, int*, const char*, int, int))0x5185E0)(&w, &h, s, (int)strlen(s), font); } __except (1) {}
        float ax, ay;
        if (w > 0 && HudAnchor((float)x, (float)y, w * k, h * k, &ax, &ay)) {
            x = HudRound(ax + (x - ax) * g_hudK); y = HudRound(ay + (y - ay) * g_hudK); k *= g_hudK;
        }
    }
    DWORD col = *(volatile DWORD*)0x91327C;           // the colour the game chose (orange when the clip is low)
    int a = *(volatile BYTE*)0x7367AB;
    int ca = (int)((col >> 24) & 0xFF);              // v0.91: the text's OWN alpha (0x91327F) - it fades out on a weapon
    if (ca < a) a = ca;                               // switch; the dark edge used only the HUD alpha and stayed visible
    ((void (__cdecl*)(int, int, int, int))0x510B60)(30, 30, 32, a);
    g_hudInText = g_hudScaling;                       // v1.53: k already in the text scale - letters not again
    for (int d = 0; d < 4; ++d)
        ((TextK_t)0x518800)(x + (d == 0 ? 1 : d == 1 ? -1 : 0), y + (d == 2 ? 1 : d == 3 ? -1 : 0), FBits(k), FBits(k), s, font, sx, sy);
    *(volatile DWORD*)0x91327C = col;
    ((TextK_t)0x518800)(x, y, FBits(k), FBits(k), s, font, sx, sy);
    g_hudInText = 0;
}
// the ammo text (OnTextDrawn, return address 0x46C5C7): f[15] entity, f[35] weapon type, f[38] pickup-card flag
static void H04Ammo(DWORD* f)
{
    if (!H04Weapons() || (BYTE)f[38] != 0 || g_h04BoxX == -99999) return;
    if (H04Switching(f + 7)) { g_skipOnce = 1; return; }   // v1.121: switching - no numbers without the gun
    if (g_h04Font == -2) {
        __try { g_h04Font = ((int (__cdecl*)(const char*, int, int))0x518DC0)("digital_small.vf2", -1, 0); } __except (1) { g_h04Font = -1; }
        Log("2004 hud: digital_small.vf2 font %d", g_h04Font);
    }
    if (g_h04Font < 0) return;
    int bx = (int)f[1] - *(volatile int*)0x736658, by = (int)f[2] - *(volatile int*)0x73665C;
    if (bx != g_h04BoxX) return;
    const char* clip = (const char*)f[3];
    int reserve = -1, mx = 0;
    __try {
        mx = ((int (__cdecl*)(DWORD, DWORD))0x4FDF80)(f[15], f[35]);
        if (mx > 0) reserve = ((int (__cdecl*)(DWORD, DWORD))0x4FDF40)(f[15], f[35]);
    } __except (1) { reserve = -1; }
    char cs[16]; snprintf(cs, sizeof(cs), "%03d", clip ? atoi(clip) : 0);
    H04Text(bx + 37, by + 53, cs, g_h04Font, 21.0f, f[5], f[6]);       // "030" at 522,429 (21 px)
    if (reserve >= 0) {
        int w = 0, h = 0;
        __try { ((void (__cdecl*)(int*, int*, const char*, int, int))0x5185E0)(&w, &h, cs, (int)strlen(cs), g_h04Font); } __except (1) {}
        int fh = 14; __try { fh = ((int (__cdecl*)(int))0x5185B0)(g_h04Font); } __except (1) {}
        int cw = fh > 0 ? (int)(w * 21.0f / fh) : 44;
        char rs[16]; snprintf(rs, sizeof(rs), "%03d", reserve);
        H04Text(bx + 37 + cw + 2, by + 53 + 21 - 13, rs, g_h04Font, 13.0f, f[5], f[6]);   // "396" 13 px, same baseline
    }
    g_skipOnce = 1;
}
static void InstallHud2004()
{
    PatchCall(0x46A712, (void*)Hook_H04MetersBg, 0x510C80);    // meters_bg -> the 2004 health cluster
    PatchCall(0x46A98F, (void*)Hook_H04Skip20, 0x510C20);      // health damage-drain bar
    PatchCall(0x46AA76, (void*)Hook_H04Skip20, 0x510C20);      // health bar
    PatchCall(0x46AB36, (void*)Hook_H04Skip80, 0x510C80);      // slaughter meter
    PatchCall(0x46AB87, (void*)Hook_H04Skip80, 0x510C80);      // meters outline
    PatchCall(0x46ACA0, (void*)Hook_H04Skip80, 0x510C80);      // skull: hit shake
    PatchCall(0x46AD0E, (void*)Hook_H04Skip80, 0x510C80);      // skull: ghosts
    PatchCall(0x46AE36, (void*)Hook_H04Skip80, 0x510C80);      // skull: low-health pulse
    PatchCall(0x46AE87, (void*)Hook_H04Skip80, 0x510C80);      // skull: normal
    PatchCall(0x46C3FB, (void*)Hook_H04WeaponFrame, 0x510C80); // weapon box frame -> brackets
    PatchCall(0x46C05A, (void*)Hook_H04SmallIcon, 0x510C20);   // v0.54.5: small holstered-weapon picture (hidden)
    PatchCall(0x46C76F, (void*)Hook_H04SkipReserve, 0x510C80); // reserve bar (the 2004 HUD shows the number)
}
// v0.63: full-screen effect quads at exact pixel centres. The black & white screen copies the scene into a texture
// (0x519710 -> quad 0x9131D0 via 0x519B80 at 0x519821) and draws it back (0x514BC0 -> 0x519B80 at 0x514FB3), both
// with corners on pixel EDGES (0..W, uv 0..1) and no D3D9 half-pixel shift -> every pixel samples exactly between
// two texels. Native D3D9 rounds that the same way everywhere; DXVK (Steam Deck) rounded one column differently =
// a thin dark vertical line at x ~1178 of 1280 in Slaughter mode / env-kill B&W (Deck screens Nov 14). The wrapper
// passes a copy of the corners moved by -0.5 px (exact 1:1 copy everywhere). [Display] EffectPixelFix=0 = off.
static int g_fxHalfPixel = 1;
typedef void (__cdecl* FxQuad_t)(int, int, const float*, int, int, int);
// v0.73 diag: sizes of the screen textures / back buffer / depth buffer and the target + viewport while the screen
// copy is drawn (the Deck line could be a size mismatch: Vulkan draws only where every attachment exists).
static void FxSizeLog(const char* when)
{
#ifdef EC_RELEASE
    return;                                                // test log - not in the release
#endif
    static int left = 3; if (left <= 0) return; --left;
    __try {
        void* dev = *(void**)0x913C48; if (!dev) return;
        typedef long (__stdcall* Desc_t)(void*, int, DWORD*);
        typedef long (__stdcall* SDesc_t)(void*, DWORD*);
        typedef long (__stdcall* Get_t)(void*, void**);
        typedef unsigned long (__stdcall* Rel_t)(void*);
        char b[600]; int o = snprintf(b, sizeof(b), "fx sizes (%s):", when);
        static const DWORD texs[3] = { 0x913C5C, 0x913C54, 0x913C64 };
        for (DWORD g : texs) {
            void* tx = *(void**)g; DWORD d[8] = {};
            if (tx && ((Desc_t)(*(void***)tx)[14])(tx, 0, d) >= 0) o += snprintf(b + o, sizeof(b) - o, " tex[%X] %ux%u fmt %u;", g, d[6], d[7], d[0]);
        }
        static const DWORD surfs[2] = { 0x913C70, 0x913C74 };
        for (DWORD g : surfs) {
            void* s = *(void**)g; DWORD d[8] = {};
            if (s && ((SDesc_t)(*(void***)s)[8])(s, d) >= 0) o += snprintf(b + o, sizeof(b) - o, " %s %ux%u fmt %u ms %u;", g == 0x913C70 ? "backbuf" : "depth", d[6], d[7], d[0], d[5]);
        }
        void* rt = nullptr; void* ds = nullptr;
        if (((Get_t)(*(void***)dev)[32])(dev, &rt) >= 0 && rt) {
            DWORD d[8] = {}; ((SDesc_t)(*(void***)rt)[8])(rt, d);
            o += snprintf(b + o, sizeof(b) - o, " current target %ux%u;", d[6], d[7]); ((Rel_t)(*(void***)rt)[2])(rt);
        }
        if (((Get_t)(*(void***)dev)[33])(dev, &ds) >= 0 && ds) {
            DWORD d[8] = {}; ((SDesc_t)(*(void***)ds)[8])(ds, d);
            o += snprintf(b + o, sizeof(b) - o, " current depth %ux%u;", d[6], d[7]); ((Rel_t)(*(void***)ds)[2])(ds);
        }
        DWORD vp[6] = {};
        if (((SDesc_t)(*(void***)dev)[41])(dev, vp) >= 0) o += snprintf(b + o, sizeof(b) - o, " viewport %u,%u %ux%u", vp[0], vp[1], vp[2], vp[3]);
        Log("%s", b);
    } __except (1) { Log("fx sizes: failed"); }
}
static void __cdecl Hook_FxCopy(int tex, int n, const float* v, int a, int b, int c);
static void __cdecl Hook_FxQuad(int tex, int n, const float* v, int a, int b, int c)
{
    float tmp[8 * 8];
    if (g_fxHalfPixel && v && n > 0 && n <= 8) {
        memcpy(tmp, v, n * 32);
        for (int i = 0; i < n; ++i) { tmp[i * 8] -= 0.5f; tmp[i * 8 + 1] -= 0.5f; }
        v = tmp;
    }
    ((FxQuad_t)0x519B80)(tex, n, v, a, b, c);
}
// v0.65 diagnostic (B&W line on the Deck only, gone without the Widescreen Fix): log what the black & white frame
// draws - the two full-screen tint rectangles (0x5110B0 at 0x45D632 / 0x45D875: x, y, w, h = viewport size
// [0x913264] x [0x913268]), the viewport / clip rectangle and the screen size, and the Slaughter zoom quad (0x5144FE).
// A few lines per black & white start, nothing changes on screen.
static int g_fxLogLeft = 0;
static DWORD g_fxLogLast = 0;
static void FxLogArm()
{
    if (GetTickCount() - g_fxLogLast > 20000) g_fxLogLeft = 6;   // new burst at most every 20 s
    g_fxLogLast = GetTickCount();
}
static void FxLogScreen(const char* what)
{
    Log("fx %s: screen %dx%d, viewport %d,%d %dx%d, clip x %d..%d y %d..%d", what,
        *(volatile int*)0x913250, *(volatile int*)0x913254, *(volatile int*)0x91325C, *(volatile int*)0x913260,
        *(volatile int*)0x913264, *(volatile int*)0x913268, *(volatile int*)0x91326C, *(volatile int*)0x913270,
        *(volatile int*)0x913274, *(volatile int*)0x913278);
}
typedef void (__cdecl* FxRect_t)(int, int, int, int, int, int);
static void __cdecl Hook_FxRect(int x, int y, int w, int h, int a, int b)
{
    FxBigLog("rect", -1, x, y, w, h, _ReturnAddress());
    // v1.56: filled rectangles are enlarged with the HUD too (interrogation stress needle 0x46488F / 0x46497C stayed at
    // its native spot and floated off the bar; caption box fill 0x466F13). Full-screen tints pass (HudAnchor: > 60 %).
    float ax, ay;
    if (g_hudScaling && !g_hudInText && w > 0 && h > 0 && HudAnchor((float)x, (float)y, (float)w, (float)h, &ax, &ay)) {
        float k = g_hudK;
        int nx = HudRound(ax + (x - ax) * k), ny = HudRound(ay + (y - ay) * k);
        int nx1 = HudRound(ax + (x + w - ax) * k), ny1 = HudRound(ay + (y + h - ay) * k);
        x = nx; y = ny; w = max(1, nx1 - nx); h = max(1, ny1 - ny);
    }
    if (g_fxLogLeft > 0) { --g_fxLogLeft; Log("fx tint rect %d,%d %dx%d", x, y, w, h); FxLogScreen("at tint"); }
    ((FxRect_t)0x5110B0)(x, y, w, h, a, b);
}
static void __cdecl Hook_FxZoom(int tex, int n, const float* v, int a, int b, int c)
{
    if (g_fxLogLeft > 0 && v && n == 4) {
        --g_fxLogLeft;
        Log("fx zoom quad x %.1f..%.1f y %.1f..%.1f uv %.3f..%.3f", v[0], v[8], v[1], v[17], v[4], v[12]);
    }
    Hook_FxQuad(tex, n, v, a, b, c);
}
static void __cdecl Hook_FxBW(int tex, int n, const float* v, int a, int b, int c)
{
    g_fxBwAt = GetTickCount() | 1;
    FxLogArm();
    if (g_fxLogLeft > 0 && v && n == 4) {
        --g_fxLogLeft;
        Log("fx b&w quad x %.1f..%.1f y %.1f..%.1f uv %.3f..%.3f", v[0], v[8], v[1], v[17], v[4], v[12]);
        FxLogScreen("at b&w");
    }
    Hook_FxQuad(tex, n, v, a, b, c);
}
// v0.66: THE B&W LINE (Deck). Slaughter mode (FUN_00463490, player +0x1F3) draws texture [0x61FAAC] as 4 mirrored
// screen-quarter tiles, twice, the 2nd time with a random split (+-4 px) - through 0x510C20 -> 0x519CA0. The
// Widescreen Fix hooks that inner call (0x510C68) and reshapes some quarter-screen pictures as if they were 4:3
// screens; at 1280x800 the right tiles end near x 1173 (+ the jitter) -> a thin edge that the b&w copy + Slaughter
// zoom then shows as a moving dark line (Deck test 2: no line without the fix). The 8 tile calls now go straight to
// 0x519CA0 (exactly what 0x510C20 does, minus the fix's reshaping). [Display] SlaughterTileFix=0 = old way.
static int g_slTileFix = 1;
typedef int (__cdecl* PicRaw_t)(int, int, int, int, int, int, int, int, int, int, int, DWORD, DWORD, int);
static int __cdecl Hook_SlTile(int tex, int x, int y, int w, int h, int u0, int v0, int u1, int v1, int fx, int fy,
                               DWORD a, DWORD b, int z)
{
    FxBigLog("slaughter tile", tex, x, y, w, h, _ReturnAddress());
    if (!g_slTileFix) return ((PicRaw_t)0x510C20)(tex, x, y, w, h, u0, v0, u1, v1, fx, fy, a, b, z);
    if (tex == -1) return 0;
    return ((PicRaw_t)0x519CA0)(tex, x, y, w, h, u0, v0, u1, v1, fx, fy, a, b, 0);
}
// v0.71 DIAGNOSTIC (B&W line, Deck only): while the black & white screen is on, every 2D draw that has an edge near
// x 1160..1190 is counted per caller and written to the log (what draws the line at ~1173 = right edge of a centred
// 4:3 area at 1280x800). Entry hooks on the three lowest 2D draws, so draws coming from other plugins (Widescreen
// Fix) are seen too: 0x519B80 (vertex quad), 0x519CA0 (picture), 0x5110B0 (filled rectangle).
// [Developer] LineDiag=0 = off. Nothing changes on screen.
#ifdef EC_RELEASE
static const char* kBuildKind = " (release)";
#else
static const char* kBuildKind = "";
#endif
static int g_lineDiag = 1;
static int g_devMenuPreview = -99;   // v0.72 [Developer] MenuPreview (laptop screenshots, no pad): -3 list, -1..15 level page
static void* EntryHook(DWORD at, int len, const BYTE* expect, void* hook, const char* what)
{
    if (memcmp((void*)at, expect, len) != 0) {
        Log("entry hook: %s at %08X has other bytes (%02X %02X %02X ...) - not hooked", what, at,
            ((BYTE*)at)[0], ((BYTE*)at)[1], ((BYTE*)at)[2]);
        return nullptr;
    }
    BYTE* tr = (BYTE*)VirtualAlloc(nullptr, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!tr) return nullptr;
    memcpy(tr, (void*)at, len);
    tr[len] = 0xE9; *(DWORD*)(tr + len + 1) = (at + len) - (DWORD)(tr + len + 5);
    DWORD old; VirtualProtect((void*)at, len, PAGE_EXECUTE_READWRITE, &old);
    *(BYTE*)at = 0xE9; *(DWORD*)(at + 1) = (DWORD)hook - (at + 5);
    for (int i = 5; i < len; ++i) ((BYTE*)at)[i] = 0x90;
    VirtualProtect((void*)at, len, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)at, len);
    FlushInstructionCache(GetCurrentProcess(), tr, 32);
    Log("entry hook: %s hooked at %08X", what, at);
    return tr;
}
static void DiagWhere(DWORD a, char* out, int sz)
{
    HMODULE m = nullptr; char nm[MAX_PATH] = "?";
    if (a && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)a, &m) && m) {
        GetModuleFileNameA(m, nm, MAX_PATH);
        const char* b = strrchr(nm, '\\'); b = b ? b + 1 : nm;
        if ((DWORD)m == 0x400000) snprintf(out, sz, "%08X", a); else snprintf(out, sz, "%s+%X", b, a - (DWORD)m);
    } else snprintf(out, sz, "%08X", a);
}
struct DiagRow { DWORD ret, game; char kind; int tex; float x0, x1, y0, y1, u0, u1; int n; };
static DiagRow g_diagRows[48]; static int g_diagN = 0, g_diagLines = 0; static DWORD g_diagDump = 0;
static bool DiagActive() { return g_lineDiag && g_fxBwAt && GetTickCount() - g_fxBwAt < 500; }
static bool Near(float x)                               // the right edge of a centred 4:3 area (1173.3 at 1280x800) +-14 px
{
    float W = (float)*(volatile int*)0x913250, H = (float)*(volatile int*)0x913254, e = (W + H * 4.f / 3.f) * 0.5f;
    return x >= e - 14.f && x <= e + 14.f;
}
static void DiagNote(char kind, int tex, float x0, float x1, float y0, float y1, float u0, float u1, DWORD ret, const DWORD* stack)
{
    DWORD game = 0;                                        // first game return address on the stack (caller of a plugin)
    if (ret < 0x401000 || ret > 0x5EB000)
        for (int i = 0; i < 96 && !game; ++i) {
            DWORD r = 0;
            __try { r = stack[i]; if (r > 0x401005 && r < 0x5EB000 && *(BYTE*)(r - 5) == 0xE8) game = r; } __except (1) { break; }
        }
    for (int i = 0; i < g_diagN; ++i) {
        DiagRow& d = g_diagRows[i];
        if (d.ret == ret && d.kind == kind && d.tex == tex) { ++d.n; return; }
    }
    if (g_diagN < 48) g_diagRows[g_diagN++] = { ret, game, kind, tex, x0, x1, y0, y1, u0, u1, 1 };
}
static void DiagDump()
{
    if (!g_diagN || g_diagLines > 400 || GetTickCount() - g_diagDump < 4000) return;
    g_diagDump = GetTickCount();
    int W = *(volatile int*)0x913250, H = *(volatile int*)0x913254;
    Log("line diag: draws with an edge at the 4:3 right edge x %.1f +-14 during black & white (screen %dx%d):", (W + H * 4.f / 3.f) * 0.5f, W, H);
    for (int i = 0; i < g_diagN; ++i) {
        DiagRow& d = g_diagRows[i]; char a[96], b[96]; DiagWhere(d.ret, a, sizeof(a)); DiagWhere(d.game, b, sizeof(b));
        Log("  %c tex %d x %.2f..%.2f y %.2f..%.2f u %.3f..%.3f  x%d  from %s%s%s", d.kind, d.tex, d.x0, d.x1, d.y0, d.y1,
            d.u0, d.u1, d.n, a, d.game ? "  game caller " : "", d.game ? b : "");
        ++g_diagLines;
    }
    g_diagN = 0;
}
typedef void (__cdecl* DQuad_t)(int, int, const float*, int, int, int);
typedef int (__cdecl* DPic_t)(int, int, int, int, int, int, int, int, int, int, int, DWORD, DWORD, int);
typedef void (__cdecl* DRect_t)(int, int, int, int, int, int);
static DQuad_t g_trQuad; static DPic_t g_trPic; static DRect_t g_trRect;
static void __cdecl EH_Quad(int tex, int n, const float* v, int a, int b, int c)
{
    if (DiagActive() && v && n > 0 && n <= 64) {
        __try {
            float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f, u0 = 1e9f, u1 = -1e9f;
            for (int i = 0; i < n; ++i) {
                const float* p = v + i * 8;
                if (p[0] < x0) x0 = p[0]; if (p[0] > x1) x1 = p[0]; if (p[1] < y0) y0 = p[1]; if (p[1] > y1) y1 = p[1];
                if (p[4] < u0) u0 = p[4]; if (p[4] > u1) u1 = p[4];
            }
            if (Near(x0) || Near(x1)) DiagNote('Q', tex, x0, x1, y0, y1, u0, u1, (DWORD)(size_t)_ReturnAddress(), (const DWORD*)&tex);
        } __except (1) {}
        DiagDump();
    }
    g_trQuad(tex, n, v, a, b, c);
}
static int __cdecl EH_Pic(int tex, int x, int y, int w, int h, int u0, int v0, int u1, int v1, int fx, int fy, DWORD a, DWORD b, int z)
{
    if (DiagActive()) {
        if (Near((float)x) || Near((float)(x + w)))
            DiagNote('P', tex, (float)x, (float)(x + w), (float)y, (float)(y + h), (float)u0, (float)u1, (DWORD)(size_t)_ReturnAddress(), (const DWORD*)&tex);
        DiagDump();
    }
    return g_trPic(tex, x, y, w, h, u0, v0, u1, v1, fx, fy, a, b, z);
}
static void __cdecl EH_Rect(int x, int y, int w, int h, int a, int b)
{
    if (DiagActive()) {
        if (Near((float)x) || Near((float)(x + w)))
            DiagNote('R', -1, (float)x, (float)(x + w), (float)y, (float)(y + h), 0, 0, (DWORD)(size_t)_ReturnAddress(), (const DWORD*)&x);
        DiagDump();
    }
    g_trRect(x, y, w, h, a, b);
}
static bool FusionFixPresent();
static void InstallLineDiag()
{
    if (!g_lineDiag) return;
    if (FusionFixPresent()) { Log("line diag: skipped (Fusion Fix present - it scans these functions)"); return; }
    static const BYTE q[] = { 0x53, 0x8B, 0x5C, 0x24, 0x1C };                                  // push ebx; mov ebx,[esp+1C]
    static const BYTE p[] = { 0x8B, 0x4C, 0x24, 0x10, 0xB8, 0x01, 0x00, 0x00, 0x00 };          // mov ecx,[esp+10]; mov eax,1
    static const BYTE r[] = { 0x8B, 0x4C, 0x24, 0x0C, 0x8B, 0x44, 0x24, 0x04 };                // mov ecx,[esp+C]; mov eax,[esp+4]
    g_trQuad = (DQuad_t)EntryHook(0x519B80, 5, q, (void*)EH_Quad, "quad draw");
    g_trPic  = (DPic_t)EntryHook(0x519CA0, 9, p, (void*)EH_Pic, "picture draw");
    g_trRect = (DRect_t)EntryHook(0x5110B0, 8, r, (void*)EH_Rect, "rectangle draw");
}
static void __cdecl Hook_FxCopy(int tex, int n, const float* v, int a, int b, int c)
{
    if (g_fxBwAt && GetTickCount() - g_fxBwAt < 500) FxSizeLog("b&w screen copy");
    Hook_FxQuad(tex, n, v, a, b, c);
}
static void InstallFxHalfPixel()
{
    InstallLineDiag();   // v0.71 diag
    PatchCall(0x412C4E, (void*)Hook_GibRoll, 0x410F00);   // v0.76 dev: [Developer] AlwaysGib
    for (DWORD s : { 0x4636A0u, 0x46372Eu, 0x4637BEu, 0x46386Eu, 0x463942u, 0x4639D2u, 0x463A61u, 0x463B10u })
        PatchCall(s, (void*)Hook_SlTile, 0x510C20);       // v0.66: Slaughter tiles past the Widescreen Fix
    PatchCall(0x519821, (void*)Hook_FxCopy, 0x519B80);   // screen copy (all screen effects) - v0.73: + size log
    PatchCall(0x514FB3, (void*)Hook_FxBW, 0x519B80);     // black & white draw (v0.65: + log)
    PatchCall(0x5144FE, (void*)Hook_FxZoom, 0x519B80);   // v0.65: Slaughter zoom overlay (half-pixel + log)
    PatchCallsTo(0x401000, 0x5EB000, 0x5110B0, (void*)Hook_FxRect, "rectangle draw (b&w diag)");   // v0.65 (log only)
}
// ---------------------------------------------------------------- v0.89-v0.96: black Colt for the Punisher only
// Every Colt holder shares ONE model and its texture handles: lod = [[model+0x68]+0x84], count [lod+0xB8], handles
// lod+0x54+i*4. Held guns are drawn by the weapon-object draw: call 0x51C2D0(model, pos*, orient*, light*, 0) at
// 0x50476E with EBP = the weapon object (Deck logs v0.92 / v0.94: 0x430810's calls 0x430A41 / 0x430B6F are props or
// never run). The Punisher's weapon objects sit at player +0x4E4 / +0x4E8 / +0x4EC (attach slots 6 / 5 / 7, 0x5053F0).
// While HIS gun is drawn, any handle named "3rd-colt.tga" is swapped for "3rd-colt_pun.tga" (mini.vpp always_loaded.ceg
// via the installer part "blackcolt", or a test level's wep_colt.ceg), then put back right after. Name of a handle =
// 0x50BFF0(h) (record +0x10, empty slots give 0x10); lookup without creating a stand-in = 0x50BE30(name) (-1 = not
// loaded). [Weapons] BlackColt=1 (menu: Weapons page).
static int   g_blackColt = 1;
static DWORD g_bcEnt = 0, g_bcModel = 0, g_bcLod = 0, g_bcRet3 = 0, g_bcEbp = 0;
static int   g_bcSwapIdx[8], g_bcSwapN = 0, g_bcOld = -1, g_bcPun = -1, g_bcLogs = 0, g_bcColtSeen = -2;
static int BcHandleIs(int h, const char* want)
{
    const char* n = nullptr;
    __try { n = ((const char* (__cdecl*)(int))0x50BFF0)(h); } __except (1) { n = nullptr; }
    if ((DWORD)n < 0x10000) return 0;
    char a[40]; int i = 0;
    __try { for (; n[i] && i < 39; ++i) a[i] = (char)tolower((unsigned char)n[i]); } __except (1) { return 0; }
    a[i] = 0;
    size_t L = strlen(want);
    return strncmp(a, want, L) == 0 && (a[L] == 0 || strcmp(a + L, ".tga") == 0);
}
static void __cdecl BcPre()
{
    g_bcSwapN = 0;
    if (!g_blackColt || !g_bcModel || !g_bcEnt) return;
    __try {
        DWORD lods = *(volatile DWORD*)(g_bcModel + 0x68); if (!lods) return;
        DWORD lod = *(volatile DWORD*)(lods + 0x84); if (!lod) return;
        int n = *(volatile int*)(lod + 0xB8); if (n <= 0 || n > 25) return;
        for (int i = 0; i < n && g_bcSwapN < 8; ++i) {
            int h = *(volatile int*)(lod + 0x54 + 4 * i);
            if (h < 0 || !BcHandleIs(h, "3rd-colt")) continue;
            if (h != g_bcColtSeen) {          // new level (handles change) -> look the black texture up once
                g_bcColtSeen = h;
                __try { g_bcPun = ((int (__cdecl*)(const char*))0x50BE30)("3rd-colt_pun.tga"); } __except (1) { g_bcPun = -1; }
                if (g_bcPun < 0) __try { g_bcPun = ((int (__cdecl*)(const char*))0x50BE30)("3rd-colt_pun"); } __except (1) { g_bcPun = -1; }
                Log("black Colt: Colt texture handle %d, black one %d%s", h, g_bcPun, g_bcPun < 0 ? " (not installed - normal Colt)" : "");
            }
            if (g_bcPun < 0) return;
            g_bcLod = lod; g_bcOld = h; g_bcSwapIdx[g_bcSwapN++] = i;
            *(volatile int*)(lod + 0x54 + 4 * i) = g_bcPun;
        }
        if (g_bcSwapN && g_bcLogs < 1) { ++g_bcLogs; Log("black Colt: the Punisher's Colt drawn black"); }
    } __except (1) { g_bcSwapN = 0; }
}
static void __cdecl BcPost()
{
    __try { for (int k = 0; k < g_bcSwapN; ++k) *(volatile int*)(g_bcLod + 0x54 + 4 * g_bcSwapIdx[k]) = g_bcOld; } __except (1) {}
    g_bcSwapN = 0;
}
static void ColtDiagCheck();
static DWORD g_cdRet = 0, g_cdModel = 0, g_bcCallRet = 0; static int g_cdOn = 0;
static void __cdecl BcPreGun()
{
    if (g_cdOn) { g_cdRet = g_bcCallRet; g_cdModel = g_bcModel; ColtDiagCheck(); }
    g_bcEnt = 0;
    __try {
        DWORD p = *(volatile DWORD*)0x6B70FC;
        if (p && g_bcEbp && (g_bcEbp == *(volatile DWORD*)(p + 0x4E4) || g_bcEbp == *(volatile DWORD*)(p + 0x4E8) ||
                             g_bcEbp == *(volatile DWORD*)(p + 0x4EC))) g_bcEnt = p;
    } __except (1) { g_bcEnt = 0; }
    BcPre();
}
__declspec(naked) static void Hook_GunDraw()
{
    __asm {
        mov  g_bcEbp, ebp
        mov  eax, [esp]                   // v1.23 diag: which call site
        mov  g_bcCallRet, eax
        mov  eax, [esp + 4]               // arg0 = the gun model
        mov  g_bcModel, eax
        pushad
        call BcPreGun
        popad
        pop  eax                          // our caller's return address
        mov  g_bcRet3, eax
        push offset gd_back               // the original returns to us
        mov  eax, 0x51C2D0
        jmp  eax
    gd_back:
        pushad
        call BcPost
        popad
        push g_bcRet3
        ret
    }
}
// v1.23 DIAG ([Developer] ColtDiag=1): which 0x51C2D0 call site draws a model that has the Colt texture
static DWORD g_cdSeen[32]; static int g_cdN = 0;
static void __cdecl ColtDiagCheck()
{
    __try {
        DWORD lods = *(volatile DWORD*)(g_cdModel + 0x68); if (!lods) return;
        DWORD lod = *(volatile DWORD*)(lods + 0x84); if (!lod) return;
        int n = *(volatile int*)(lod + 0xB8); if (n <= 0 || n > 25) return;
        for (int i = 0; i < n; ++i) {
            int h = *(volatile int*)(lod + 0x54 + 4 * i);
            if (h < 0) continue;
            const char* tn = nullptr; __try { tn = ((const char* (__cdecl*)(int))0x50BFF0)(h); } __except (1) { tn = nullptr; }
            if ((DWORD)tn < 0x10000 || _strnicmp(tn, "3rd-", 4)) continue;   // weapon textures (3rd-colt, 3rd-shotgun ...)
            static char seenTx[32][40]; static int nTx = 0; bool dup = false;
            for (int k = 0; k < nTx; ++k) if (!_stricmp(seenTx[k], tn) && g_cdSeen[k] == g_cdRet) dup = true;
            if (dup) return;
            if (nTx < 32) { strncpy(seenTx[nTx], tn, 39); g_cdSeen[nTx++] = g_cdRet; }
            Log("colt diag: weapon texture %s drawn from call site %08X", tn, g_cdRet - 5);
            return;
            if (g_cdN < 32) g_cdSeen[g_cdN++] = g_cdRet;
            Log("colt diag: Colt model drawn from call site %08X (model %08X)", g_cdRet - 5, g_cdModel);
            return;
        }
    } __except (1) {}
}
__declspec(naked) static void ColtDiagDraw()
{
    __asm {
        mov  eax, [esp]
        mov  g_cdRet, eax
        mov  eax, [esp + 4]
        mov  g_cdModel, eax
        pushad
        call ColtDiagCheck
        popad
        mov  eax, 0x51C2D0
        jmp  eax
    }
}
static void InstallColtDiag()
{
    static const DWORD sites[] = { 0x408C61, 0x4157B2, 0x43100A, 0x452DF1, 0x452F78, 0x452FB9, 0x4530CF, 0x45317F,
                                   0x490378, 0x4AE337, 0x508B9B, 0x50A310, 0x50AC31, 0x53E10B, 0x53E15D };
    for (DWORD a : sites) PatchCall(a, (void*)ColtDiagDraw, 0x51C2D0);
    g_cdOn = 1;
    Log("colt diag: %d draw sites watched", (int)(sizeof(sites) / sizeof(sites[0])));
}
// v1.23 (Deck: holstered black Colts still silver): the holstered gun BODIES are drawn by 0x430670 (prop draw, from the
// slot loop 0x4309A4 over ent +0x8A4[19]) at 0x4307FD - laptop diag: 3rd-qa93 / 3rd-remington870 from there, while
// 0x4FE585 only draws the add-ons. At the call: ebx = the model; the caller's EBX (the entity) is saved at [esp+0x1C]
// (+4 inside the hook). Only the player's own holstered Colts get the black paint.
static DWORD g_bcPropEnt = 0, g_bcRet4 = 0;
static void __cdecl BcPreProp()
{
    g_bcEnt = 0;
    __try { DWORD p = *(volatile DWORD*)0x6B70FC; if (p && g_bcPropEnt == p) g_bcEnt = p; } __except (1) { g_bcEnt = 0; }
    static int seen = 0;
    if (g_bcEnt && !seen) { seen = 1; Log("black Colt: the player's holstered weapons are drawn here (model %08X)", g_bcModel); }
    BcPre();
}
__declspec(naked) static void Hook_PropDraw()
{
    __asm {
        mov  eax, [esp + 0x20]            // the entity (0x430670 saved the caller's EBX)
        mov  g_bcPropEnt, eax
        mov  eax, [esp + 4]               // arg0 = the model
        mov  g_bcModel, eax
        pushad
        call BcPreProp
        popad
        pop  eax
        mov  g_bcRet4, eax
        push offset pd_back
        mov  eax, 0x51C2D0
        jmp  eax
    pd_back:
        pushad
        call BcPost
        popad
        push g_bcRet4
        ret
    }
}
// v0.90: the Colt's HUD / pickup picture. Every texture bind goes through 0x519670(handle, stage, w*, h*) (2D:
// 0x510C80 -> 0x519CA0 -> 0x5183B0 -> 0x519670), so a 6-byte detour at its start (mov eax,[esp+4] / test eax,eax)
// remaps handles: every bitmap named ws_colt (misc.vpp + a level's own copy; the PC HUD uses it - colt_b / colt_t are
// never loaded, Deck log v0.94) or colt_b / colt_t (kept in case) -> its "_pun" twin when that is loaded. Map rebuilt
// every 1.5 s (handles change per level). Only the Punisher's HUD shows these pictures, so a global swap is right.
static volatile int g_icoN = 0;
static int g_icoFrom[16], g_icoTo[16];
// v1.04: the blood our tables.vpp adds to 4 special kills (casket slam, propeller, semi trailer press, BB fridge)
// follows [Gore] EnvKillBlood too. Groups are rebuilt from env_kills.tbl at every level load (0x4D49F0 at 0x49C94A)
// into level-pool records (pointer slots 0x7E2DC0, count 0x7E2E14; record +0x00 = the group's ordinal, name lookup
// 0x4D1450(name) -> ordinal). Damage1 = [group+0xD0]: +0x0C EffectDamage id, +0x10 EffectPos (0 default/feet,
// 1 head, 2 neck), +0x14 EffectTime id, +0x18 ms. Effect id by name 0x40E440 (0 / -1 = none). Every 1.5 s: a new
// record -> remember what OUR table put there; then write ours (Extended) or the retail values (Original).
extern int g_envKillBlood;
struct EnvFx { const char* group; const char* dmg; int pos; const char* time; DWORD rec; int ours[4]; };
static EnvFx g_envFx[4] = {
    { "Mortuary Casket", "blood_area2", 1, nullptr },   // retail: blood_area2 at the head
    { "Harbor Propeller", nullptr, -1, nullptr },       // retail: EffectTime commented out = none
    { "Harbor Semi Trailer", nullptr, -1, nullptr },    // retail: EffectDamage commented out = none
    { "Russian BB Fridge", nullptr, -1, nullptr } };    // retail: EffectDamage commented out = none
static void EnvFxTick()
{
    __try {
        int cnt = *(volatile int*)0x7E2E14; if (cnt <= 0 || cnt > 32) return;
        for (auto& e : g_envFx) {
            int ord = ((int (__cdecl*)(const char*))0x4D1450)(e.group);
            DWORD g = 0;
            if (ord >= 0) for (int i = 0; i < cnt; ++i) { DWORD s = *(volatile DWORD*)(0x7E2DC0 + 4 * i); if (s && *(volatile int*)s == ord) { g = s; break; } }
            if (!g) { e.rec = 0; continue; }
            BYTE* d = *(BYTE* volatile*)(g + 0xD0); if (!d) continue;
            if (e.rec != g) {                                    // freshly built from the table = our values
                e.rec = g;
                for (int k = 0; k < 4; ++k) e.ours[k] = *(volatile int*)(d + 0x0C + 4 * k);
                Log("special kills: '%s' table effects %d / pos %d / time %d (%d ms)", e.group, e.ours[0], e.ours[1], e.ours[2], e.ours[3]);
            }
            int want[4] = { e.ours[0], e.ours[1], e.ours[2], e.ours[3] };
            if (!g_envKillBlood) {
                want[0] = e.dmg ? ((int (__cdecl*)(const char*))0x40E440)(e.dmg) : 0;
                if (e.pos >= 0) want[1] = e.pos;
                want[2] = e.time ? ((int (__cdecl*)(const char*))0x40E440)(e.time) : 0;
            }
            for (int k = 0; k < 3; ++k) if (*(volatile int*)(d + 0x0C + 4 * k) != want[k]) *(volatile int*)(d + 0x0C + 4 * k) = want[k];
        }
    } __except (1) {}
}
static void BcIconRefresh()
{
    static DWORD last = 0; DWORD now = GetTickCount();
    if (now - last < 1500) return; last = now;
    EnvFxTick();                                             // v1.04
    PcSkinTick();                                            // v1.10
    if (!g_blackColt) { g_icoN = 0; return; }
    static const char* base[5] = { "colt_b", "colt_b_ro", "colt_t", "colt_t_ro", "ws_colt" };
    int to[5]; bool any = false;
    __try {
        for (int k = 0; k < 5; ++k) {
            char nm[40]; snprintf(nm, sizeof(nm), "%s_pun.tga", base[k]);
            to[k] = ((int (__cdecl*)(const char*))0x50BE30)(nm);
            if (to[k] < 0) { snprintf(nm, sizeof(nm), "%s_pun", base[k]); to[k] = ((int (__cdecl*)(const char*))0x50BE30)(nm); }
            if (to[k] >= 0) any = true;
        }
        if (!any) { g_icoN = 0; return; }
        int n = 0, cnt = *(volatile int*)0x83C3C4;
        if (cnt <= 0 || cnt > 20000) return;
        int from[16], dst[16];
        for (int h = 0; h < cnt && n < 16; ++h)
            for (int k = 0; k < 5; ++k)
                if (to[k] >= 0 && h != to[k] && BcHandleIs(h, base[k])) { from[n] = h; dst[n] = to[k]; ++n; break; }
        g_icoN = 0;                                       // the bind hook reads the arrays: switch off while copying
        for (int i = 0; i < n; ++i) { g_icoFrom[i] = from[i]; g_icoTo[i] = dst[i]; }
        static int lastN = -1;
        if (n != lastN) { lastN = n; Log("black Colt: %d HUD picture(s) shown black", n); }
        g_icoN = n;
    } __except (1) { g_icoN = 0; }
}
__declspec(naked) static void Hook_BindTexture()
{
    __asm {
        mov  eax, [esp + 4]
        mov  ecx, g_icoN
        test ecx, ecx
        jz   bt_done
    bt_loop:
        dec  ecx
        cmp  eax, [g_icoFrom + ecx * 4]
        je   bt_hit
        test ecx, ecx
        jnz  bt_loop
        jmp  bt_done
    bt_hit:
        mov  eax, [g_icoTo + ecx * 4]
        mov  [esp + 4], eax
    bt_done:
        test eax, eax
        push 0x519676
        ret
    }
}
static void EnhDraw();
bool g_frameEndHooked = false;
volatile bool g_inFrameEnd = false;
// v1.03: end of frame - 0x510F59 "mov eax,[0x913C48]" right before EndScene (0x510F61) / Present (0x510F77)
static void __cdecl FrameEndDraw()
{
    if (!g_enhOpen) return;
    g_inFrameEnd = true;
    static int fails = 0;
    __try { EnhDraw(); } __except (1) { if (fails++ < 5) Log("enhancements: end-of-frame draw failed (exception)"); }
    g_inFrameEnd = false;
}
__declspec(naked) static void Hook_FrameEnd()
{
    __asm {
        pushad
        call FrameEndDraw
        popad
        mov  eax, dword ptr ds:[0x913C48]
        push 0x510F5E
        ret
    }
}
static void InstallWeaponMods()
{
    // v1.03: end-of-frame draw (Hook_FrameEnd at 0x510F59) NOT installed - the game's 2D batch is already flushed there
    // (laptop test Nov 20: nothing drawn). Kept for a later try at the right flush point.
    PatchCall(0x50476E, (void*)Hook_GunDraw, 0x51C2D0);      // v0.95 black Colt: the held-gun draw
    // v1.20 (Deck test: holstered black Colts turned silver): holstered weapons are drawn by 0x4FE4E0 (from the prop
    // loop 0x430B6F, EBP = the weapon object there too) -> the same swap
    PatchCall(0x4FE585, (void*)Hook_GunDraw, 0x51C2D0);
    PatchCall(0x4307FD, (void*)Hook_PropDraw, 0x51C2D0);     // v1.23: holstered gun bodies
    InstallAnimSlotCapture();                                  // v1.34: fat thug hook anim
    { char di[MAX_PATH]; snprintf(di, sizeof(di), "%s\\ExtendedCut.ini", g_dir);
      if (GetPrivateProfileIntA("Developer", "ColtDiag", 0, di)) InstallColtDiag(); }   // v1.23 diag
    {   // v0.90 black Colt HUD picture: detour the texture bind 0x519670 (8B 44 24 04 85 C0)
        static const BYTE expect[6] = { 0x8B, 0x44, 0x24, 0x04, 0x85, 0xC0 };
        if (memcmp((void*)0x519670, expect, 6) == 0) { PatchJmpOrCall(0x519670, 0xE9, (void*)Hook_BindTexture, 6); Log("hooked texture bind 0x519670 (black Colt picture)"); }
        else Log("texture bind 0x519670 not as expected - black Colt picture off");
    }
    InstallFxHalfPixel();
    InstallHud2004();   // v0.53 (must run before InstallHudScale, like the other HUD PatchCalls here)
    PatchCall(0x5054BD, (void*)Hook_Attach, 0x4FDD50);
    PatchCall(0x5054D7, (void*)Hook_Attach, 0x4FDD50);
    PatchCall(0x5054F1, (void*)Hook_Attach, 0x4FDD50);
    PatchCall(0x50550B, (void*)Hook_Attach, 0x4FDD50);
    PatchCall(0x4D11DF, (void*)Hook_Attach, 0x4FDD50);
    PatchCall(0x4D11FF, (void*)Hook_Attach, 0x4FDD50);
    PatchCall(0x46C4A3, (void*)Hook_HudWeaponIcon, 0x510C80);   // v0.36: M16 launcher icon (beta HUD style)
    PatchCall(0x46CBEC, (void*)Hook_HostageIcon, 0x510C80);     // v0.37: 2004 target-cutout hostage icon
    PatchCall(0x46A276, (void*)Hook_LifebarA, 0x510BE0);        // v0.38: 2004 striped enemy lifebar
    PatchCall(0x46A41D, (void*)Hook_LifebarFrame, 0x5131B0);    // v0.38.1: frame, placed beside the enemy too
    PatchCall(0x46A4C0, (void*)Hook_LifebarB, 0x5131B0);
    PatchCall(0x4C008E, (void*)Hook_PickupCard, 0x4682D0);      // v0.37.1: pickup card picture (4 callers)
    PatchCall(0x4C01AA, (void*)Hook_PickupCard, 0x4682D0);
    PatchCall(0x4E3AC3, (void*)Hook_PickupCard, 0x4682D0);
    PatchCall(0x4E3BD5, (void*)Hook_PickupCard, 0x4682D0);
}
static void InstallComboHud()
{
    PatchCall(0x46BABB, (void*)Hook_ScoreHud, 0x46B300);
    PatchCall(0x46B549, (void*)Hook_ScoreText, 0x46F7C0);
    PatchCall(0x46B832, (void*)Hook_ScoreHudText, 0x46F7C0);
    PatchCall(0x46B936, (void*)Hook_ScoreHudText, 0x46F7C0);
    PatchCall(0x46B9FF, (void*)Hook_ScoreHudText, 0x46F7C0);
    PatchCall(0x46B806, (void*)Hook_ScoreHudText2, 0x51E8E0);
    PatchCall(0x46B437, (void*)Hook_ScoreSprite, 0x510C20);
    PatchCall(0x46B489, (void*)Hook_ScoreSprite, 0x510C20);
    // 0x46B743 (scaled combo, 0x518800) is already Hook_TitleText - it checks g_scoreHudOn
}
static void InstallPopupAndFooter()
{
    PatchCall(0x477545, (void*)Hook_PopupInput, 0x4768E0);
    int n = 0;
    n += PatchImm(0x479217, 0x5FB770, (DWORD)g_lblEnter);     // footer "Enter:"
    n += PatchImm(0x479221, 0x5FBB64, (DWORD)g_lblEsc);       // footer "Esc:"
    static const DWORD box[4] = { 0x474A3F, 0x474A4D, 0x474A6E, 0x474A8C };   // "Enter: Continue" box
    for (int i = 0; i < 4; ++i) n += PatchImm(box[i], 0x5FB770, (DWORD)g_lblEnter);
    Log("footer: %d of 6 \"Enter:\"/\"Esc:\" references redirected", n);
}

// ---------------------------------------------------------------- v0.20: in-game enhancements menu
// Pause with Start (the plain console-style pause screen), press [Enhancements] OpenButton (Y): a list of
// the plugin's settings is drawn on top of the pause screen with the game's own text function.
// D-pad / left stick: up/down = choose, left/right = change; A = toggle / change; LB/RB = page;
// X = all settings back to your defaults (ExtendedCut_defaults.ini); B (or Y / Start) = close. Changes work at once and are written
// to ExtendedCut.ini when the menu closes (only the value is replaced - your comments stay; the ini as it
// was before the first save of a session is kept as ExtendedCut.ini.bak).
//
// Draw points (all naked pass-throughs: the game's function runs unchanged, then we draw on top):
//   0x461D50  plain pause screen (pause_bg.tga + paused.tga)   - preferred, used if it runs every frame
//   0x467D00  hint messages                                    - fallback
// 0x5186B0 (DrawGameText) is watched (not changed) to learn which fonts / text scales the game uses, and
// which functions draw text while paused (logged) - in case the draw point needs to move.
static const DWORD kPaused = 0x736109;     // byte: game paused
static const DWORD kLevelFlags = 0x759BDC; // bit 0: a level is running
static DWORD g_fnPause = 0x461D50, g_fnHint = 0x467D00, g_fnText = 0x5186B0;
static DWORD g_retPause = 0, g_retHint = 0;
static int   g_hookedPause = 0, g_hookedHint = 0, g_hookedText = 0;
static DWORD g_lastPauseDraw = 0, g_pauseCalls = 0, g_hintCalls = 0, g_textCalls = 0;
static int   g_pauseStreak = 0;
static bool  g_pauseEveryFrame = false;   // 0x461D50 seen running every frame while paused
static DWORD g_drawnFrame = 0xFFFFFFFF;

// [Enhancements] ini settings
static int   g_enhOpenBtn = P_NORTH;
static int   g_enhPauseHint = 1;
static float g_enhX = 0.15f, g_enhY = 0.14f, g_enhValCol = 0.0f, g_enhCharW = 0.8f;
static int   g_enhFontSel = 0;           // 0 interface, 1 title, 2 hud, 3 current (-1)

// ---- what the game passes to DrawGameText (we copy its font numbers and scale arguments)
struct ScaleSeen { DWORD sx, sy; int n; };
static ScaleSeen g_scales[8];
static int  g_fontsSeen[12], g_fontsN = 0;
static DWORD g_pausedCallers[24]; static int g_pausedCallerN = 0;
static int  g_tminX = 1 << 30, g_tmaxX = -(1 << 30), g_tminY = 1 << 30, g_tmaxY = -(1 << 30);

extern const char* g_optText;
static DWORD g_textCaller = 0;   // v1.05
extern int g_enhLayout;
static bool PausedInLevel(); static bool PaperLate(); extern int g_enhLayout;   // v1.38
static void __cdecl OnTextDrawn(DWORD* f)    // f[0] return address, f[1..6] x, y, text, font, sx, sy
{
    g_textCaller = f[0];
    // v1.05: Extended menu (B5) opened from Options inside a level - the game draws its Options panel AFTER our menu, so
    // the panel's rows become our label: the first row "EXTENDED CUT", the rest empty (diag logs what it sees)
    if (g_enhOpen && g_enhFromOptions && (g_enhLayout == 1 || PaperLate()) && PausedInLevel() && f[0] == 0x48CE49 && f[3]) {
        static int diag = 0;
        if (diag < 8) { ++diag; __try { Log("menu: options row '%s' at %d,%d", (const char*)f[3], (int)f[1], (int)f[2]); } __except (1) {} }
        static int firstY = 1 << 30; static DWORD seenAt = 0;
        if (GetTickCount() - seenAt > 200) firstY = 1 << 30;
        seenAt = GetTickCount();
        if ((int)f[2] <= firstY) { firstY = (int)f[2]; f[3] = (DWORD)(PaperLate() ? "" : "EXTENDED CUT"); }
        else f[3] = (DWORD)"";
    }
    ++g_textCalls;
    // v0.33: the HUD ammo counter is drawn by the call at 0x46C5C2 (returns to 0x46C5C7) with the score font
    // [0x676058]. digital_small.vf2 (7-segment digits 0-9) ships in every build but no exe loads it - the beta HUD's
    // counter font. Loaded once with the game's font loader 0x518DC0 (name, -1, flag) and swapped in here.
    if (f[0] == 0x46C5C7) H04Ammo(f);   // v0.53: 2004 HUD clip + reserve numbers (sets g_skipOnce)
    // v0.87: the throwable (grenade) counter is the same kind of text: "%02d" with the score font, drawn at 0x46C936
    // (returns to 0x46C93B) when a throwable is selected - same digital font.
    if (g_betaDigitalAmmo && (f[0] == 0x46C5C7 || f[0] == 0x46C93B)) {
        static int font = -2;
        if (font == -2) {
            __try { font = ((int (__cdecl*)(const char*, int, int))0x518DC0)("digital_small.vf2", -1, 0); } __except (1) { font = -1; }
            Log("digital ammo: digital_small.vf2 loaded as font %d (score font %d)", font, *(volatile int*)0x676058);
        }
        if (font >= 0) f[4] = (DWORD)font;
        // v0.88: the 7-segment glyphs are tiny (about 16 px, thin outlines) and read faint in game - draw them a little
        // bigger ([Beta] DigitalAmmoScale, default 1.15) with the 2004 HUD's thin dark edge, and hide the game's draw.
        if (font >= 0 && !g_skipOnce && f[3] && g_digitalScale > 0.5f) {
            int fh = 0; __try { fh = ((int (__cdecl*)(int))0x5185B0)(font); } __except (1) { fh = 0; }
            if (fh <= 0) fh = 14;
            H04Text((int)f[1], (int)f[2], (const char*)f[3], font, fh * g_digitalScale, f[5], f[6]);
            g_skipOnce = 1;
        }
    }
    {   // v0.31.2 diagnostics: where (and if) the Options entry "Extended Cut" is drawn
        static int n = 0; static int lx = -99999, ly = -99999;
        if (f[3] == (DWORD)g_optText && n < 12 && ((int)f[1] != lx || (int)f[2] != ly)) {
            ++n; lx = (int)f[1]; ly = (int)f[2];
            Log("options diag: \"Extended Cut\" drawn at %d,%d by %08X (list count %d, screen fields %d %d, selected %d)",
                lx, ly, f[0], *(volatile int*)(0x74B528 + 0x168), *(volatile int*)(0x74B938 + 0x54),
                *(volatile int*)(0x74B938 + 0x58), *(volatile int*)(0x74B938 + 0x60));
        }
    }
    int x = (int)f[1], y = (int)f[2], font = (int)f[4];
    DWORD sx = f[5], sy = f[6];
    int slot = -1, weakest = 0;
    for (int i = 0; i < 8; ++i) {
        if (g_scales[i].n && g_scales[i].sx == sx && g_scales[i].sy == sy) { slot = i; break; }
        if (g_scales[i].n < g_scales[weakest].n) weakest = i;
    }
    if (slot < 0) { slot = weakest; g_scales[slot].sx = sx; g_scales[slot].sy = sy; g_scales[slot].n = 0; }
    ++g_scales[slot].n;
    bool known = false;
    for (int i = 0; i < g_fontsN; ++i) if (g_fontsSeen[i] == font) { known = true; break; }
    if (!known && g_fontsN < 12) g_fontsSeen[g_fontsN++] = font;
    if (g_textCalls < 4000) {
        if (x < g_tminX) g_tminX = x; if (x > g_tmaxX) g_tmaxX = x;
        if (y < g_tminY) g_tminY = y; if (y > g_tmaxY) g_tmaxY = y;
    } else if (g_textCalls == 4000) {
        float a, b; memcpy(&a, &g_scales[0].sx, 4); memcpy(&b, &g_scales[0].sy, 4);
        Log("text: first 4000 game texts at x %d..%d, y %d..%d; %d fonts seen", g_tminX, g_tmaxX, g_tminY, g_tmaxY, g_fontsN);
        for (int i = 0; i < 8; ++i) if (g_scales[i].n) {
            memcpy(&a, &g_scales[i].sx, 4); memcpy(&b, &g_scales[i].sy, 4);
            Log("text: scale args %08X %08X (%.3f %.3f) used %d times", g_scales[i].sx, g_scales[i].sy, a, b, g_scales[i].n);
        }
        for (int i = 0; i < g_fontsN; ++i) Log("text: font %d used", g_fontsSeen[i]);
        Log("text: font globals interface %d, title %d, hud %d", *(volatile int*)0x676054, *(volatile int*)0x67604C, *(volatile int*)0x676050);
    }
    if (*(volatile BYTE*)kPaused && (*(volatile BYTE*)kLevelFlags & 1) && g_pausedCallerN < 24) {
        DWORD r = f[0]; bool seen = false;
        for (int i = 0; i < g_pausedCallerN; ++i) if (g_pausedCallers[i] == r) { seen = true; break; }
        if (!seen) {
            g_pausedCallers[g_pausedCallerN++] = r;
            char t[40] = "";
            __try { strncpy(t, (const char*)f[3], 39); t[39] = 0; for (char* c = t; *c; ++c) if ((BYTE)*c < 32) *c = '.'; } __except (1) {}
            Log("text while paused: caller %08X font %d at %d,%d \"%s\"", r, font, x, y, t);
        }
    }
}
static bool PickScale(DWORD* sx, DWORD* sy)
{
    int best = -1;
    for (int i = 0; i < 8; ++i) if (g_scales[i].n && (best < 0 || g_scales[i].n > g_scales[best].n)) best = i;
    if (best < 0) return false;
    *sx = g_scales[best].sx; *sy = g_scales[best].sy;
    return true;
}
static bool FontSeen(int font) { for (int i = 0; i < g_fontsN; ++i) if (g_fontsSeen[i] == font) return true; return false; }
static int EnhFont()
{
    static const DWORD glob[3] = { 0x676054, 0x67604C, 0x676050 };   // interface, title, hud
    if (g_enhFontSel >= 0 && g_enhFontSel < 3) {
        int f = *(volatile int*)glob[g_enhFontSel];
        if (f >= 0 && FontSeen(f)) return f;          // only a font the game itself has drawn with
    }
    return -1;
}

// v0.29.1: "Log my position" (Extended Cut page). Player entity = *(0x6B70FC); every game object keeps its
// position at +0x1C (x y z) and its rotation at +0x28 (3 rows of 3 floats) - from the object creator 0x4ADAA0.
// ---- v0.30: "Beta content" page. Restored cut animations live in perm_mot.vpp NEXT TO the final ones (old files
// renamed pnsh_ -> pnsb_, + pnsh_hrfl_kickdoor.rfa). The game reads skeleton.tbl into a buffer (FUN_00526F90,
// __thiscall, reader object: [0] buffer, [1] cursor, [9] size) from 3 places; the plugin edits the Punisher block of
// that text before it is parsed. Values are read once at startup (anims load at startup), menu changes need a restart.
static int g_betaDives = 0;      // [Beta] Dives: 0 = final (roll), 1 = 2004 PS2-demo dives (dive to slide)
static int g_betaKick = 0;       // [Beta] RifleDoorKick: 1 = cut rifle-holding door kick
static int g_betaDivesOn = 0, g_betaKickOn = 0;   // latched at startup
static std::string g_skelText;

static std::string EditSkeleton(const char* src, int len, int* nDive, int* nKick)
{
    std::string out; out.reserve(len + 256);
    bool inPun = false; std::string grp;
    bool kickPending = false;   // v0.50.6
    int i = 0;
    while (i < len) {
        int j = i; while (j < len && src[j] != '\n') ++j;
        int e = (j < len) ? j + 1 : j;
        std::string line(src + i, e - i);
        i = e;
        const char* t = line.c_str(); while (*t == ' ' || *t == '\t') ++t;
        bool comment = t[0] == '/' && t[1] == '/';
        if (kickPending && strncmp(t, "+Trigger", 8)) {   // first line after shoot_grenade and its +Trigger lines
            out += "\t+Action:\t\t\t\t\t\t\"kick_door\"\t\t\t\t\t\"pnsh_hrfl_kickdoor.rfa\"\r\n";
            ++*nKick; kickPending = false;
        }
        if (!strncmp(t, "$Name:", 6)) inPun = strstr(t, "\"punisher\"") != nullptr;
        if (inPun && !strncmp(t, "$Group:", 7)) {
            const char* q = strchr(t, '"'); const char* q2 = q ? strchr(q + 1, '"') : nullptr;
            grp = (q && q2) ? std::string(q + 1, q2) : std::string();
        }
        if (inPun && !comment && g_betaDivesOn) {
            const char* from = nullptr; const char* to = nullptr;
            if (grp == "pistol")                              { from = "pnsh_pstl_dive"; to = "pnsb_dpst_dive"; }
            else if (grp == "pistol dual" || grp == "rifle dual") { from = "pnsh_dpst_dive"; to = "pnsb_dpst_dive"; }
            else if (grp == "rifle")                          { from = "pnsh_hrfl_dive"; to = "pnsb_hrfl_dive"; }
            size_t p;
            if (from && (p = line.find(from)) != std::string::npos) { line.replace(p, strlen(from), to); ++*nDive; }
        }
        // v0.50.3: the v0.39 "Side dives slide" test (enemy sliding dive) was removed - too glitchy (see RESUME 2026-11-07 m).
        out += line;
        // v0.50.6 FIX: v0.30-v0.50.5 put kick_door straight after the shoot_grenade line, so shoot_grenade's next line
        // '+Trigger: "release" 3' (the frame the grenade leaves) belonged to kick_door -> the M16 launcher played its
        // sound, never released the grenade and the Punisher stayed in the fire action (only move / look worked).
        if (inPun && !comment && g_betaKickOn && grp == "rifle" && strstr(t, "\"shoot_grenade\"")) kickPending = true;
    }
    return out;
}
typedef int(__thiscall* TableOpen_t)(void* self, const char* name);
static void EditSkeletonBuffer(int* o)
{
    const char* buf = (const char*)o[0]; int len = o[9];
    if (!buf || len <= 0) return;
    int nd = 0, nk = 0;
    g_skelText = EditSkeleton(buf, len, &nd, &nk);
    o[0] = o[1] = (int)g_skelText.c_str();
    o[9] = (int)g_skelText.size();
    Log("beta: skeleton.tbl edited (old dives %d lines, rifle door kick %d)", nd, nk);
}
// v0.31.3: gui.tbl sets the Options paper ("op_menu_bg") and the list area ("op_action_list", rows outside it are
// clipped) per screen size: both get one row (20) taller when the Extended Cut entry is in the list.
static bool g_optAdded = false;
static std::string g_guiText;
static void EditGuiBuffer(int* o)
{
    const char* buf = (const char*)o[0]; int len = o[9];
    if (!buf || len <= 0) return;
    std::string out; out.reserve(len + 64);
    int n = 0, i = 0;
    while (i < len) {
        int j = i; while (j < len && buf[j] != '\n') ++j;
        int e = (j < len) ? j + 1 : j;
        std::string line(buf + i, e - i);
        i = e;
        if (line.find("\"op_menu_bg\"") != std::string::npos || line.find("\"op_action_list\"") != std::string::npos) {
            size_t cut = line.find("//"); if (cut == std::string::npos) cut = line.size();
            size_t k = cut; while (k > 0 && !isdigit((unsigned char)line[k - 1])) --k;     // end of the last number
            size_t b = k; while (b > 0 && isdigit((unsigned char)line[b - 1])) --b;
            if (b < k) { line.replace(b, k - b, std::to_string(atoi(line.substr(b, k - b).c_str()) + 20)); ++n; }
        }
        out += line;
    }
    g_guiText.swap(out);
    o[0] = o[1] = (int)g_guiText.c_str();
    o[9] = (int)g_guiText.size();
    Log("options: gui.tbl edited (%d Options panel lines one row taller)", n);
}
static int __fastcall Hook_TableOpen(void* self, void*, const char* name)
{
    int r = ((TableOpen_t)0x526F90)(self, name);
    if (r == 0 && name && !_stricmp(name, "skeleton.tbl") && (g_betaDivesOn || g_betaKickOn)) {
        __try { EditSkeletonBuffer((int*)self); } __except (1) { Log("beta: skeleton.tbl edit failed"); }
    }
    if (r == 0 && name && !_stricmp(name, "gui.tbl") && g_optAdded) {
        __try { EditGuiBuffer((int*)self); } __except (1) { Log("options: gui.tbl edit failed"); }
    }
    return r;
}
// v0.64: the two Beta animation switches need the PS2-demo clips in data\perm_mot.vpp (pnsb_* dives,
// pnsh_hrfl_kickdoor.rfa). The tester build does not install them (they come from the player's PS2 demo disc
// later); without them skeleton.tbl would name clips that do not exist. Checked once at start (vpp directory names).
static int g_betaDivesHave = -1, g_betaKickHave = -1;
static void PermMotCheck()
{
    char exe[MAX_PATH]; GetModuleFileNameA(NULL, exe, MAX_PATH); if (char* q = strrchr(exe, '\\')) *q = 0;
    char path[MAX_PATH]; snprintf(path, MAX_PATH, "%s\\dvd_pc\\data\\perm_mot.vpp", exe);
    g_betaDivesHave = g_betaKickHave = 0;
    FILE* f = fopen(path, "rb");
    if (!f) { Log("beta: %s not found - Beta animation switches off", path); return; }
    std::string d; char buf[65536]; size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0 && d.size() < 64u * 1024 * 1024) d.append(buf, n);
    fclose(f);
    for (char& c : d) c = (char)tolower((unsigned char)c);
    g_betaDivesHave = d.find("pnsb_dpst_dive") != std::string::npos;
    g_betaKickHave  = d.find("pnsh_hrfl_kickdoor") != std::string::npos;
    Log("beta: PS2-demo animations in perm_mot.vpp: dives %s, rifle door kick %s", g_betaDivesHave ? "yes" : "NO",
        g_betaKickHave ? "yes" : "NO");
}
static void InstallBeta(const char* ini)
{
    g_betaDives = g_betaDivesOn = GetPrivateProfileIntA("Beta", "Dives", 0, ini) ? 1 : 0;
    g_betaKick  = g_betaKickOn  = GetPrivateProfileIntA("Beta", "RifleDoorKick", 0, ini) ? 1 : 0;
    PermMotCheck();
    if (g_betaDivesOn && !g_betaDivesHave) { g_betaDivesOn = 0; Log("beta: 2004 dives switched on but not installed - left off"); }
    if (g_betaKickOn && !g_betaKickHave)   { g_betaKickOn = 0;  Log("beta: rifle door kick switched on but not installed - left off"); }
    g_betaDigitalAmmo = GetPrivateProfileIntA("Beta", "DigitalAmmo", 0, ini) ? 1 : 0;   // v0.33: live, no restart
    { char ds[32]; GetPrivateProfileStringA("Beta", "DigitalAmmoScale", "1.15", ds, sizeof(ds), ini);   // v0.88
      g_digitalScale = (float)atof(ds); if (g_digitalScale > 2.0f) g_digitalScale = 2.0f; if (g_digitalScale < 0.0f) g_digitalScale = 0.0f; }
    g_hud2004 = GetPrivateProfileIntA("Beta", "Hud2004", 0, ini) ? 1 : 0;   // v0.53
    // v0.57: the weapon half has its own switch; an older ini without the key keeps both halves together
    g_hud2004Wep = GetPrivateProfileIntA("Beta", "Hud2004Weapons", g_hud2004, ini) ? 1 : 0;
    g_betaPausePic = (int)GetPrivateProfileIntA("Beta", "PauseControllerPicture", 0, ini);   // v0.50.9 (v0.50.10: 2 = PS2)
    if (g_betaPausePic < 0 || g_betaPausePic > 2) g_betaPausePic = 0;
    {   // v0.34.4: 0 off, 1 misaligned, 2 aligned. v0.35.2: also accept the names older builds wrote ("Misaligned")
        char v[32]; GetPrivateProfileStringA("Beta", "ComboHud", "0", v, sizeof(v), ini);
        for (char* c = v; *c; ++c) if (*c == ';' || *c == ' ' || *c == '	') { *c = 0; break; }
        g_betaComboHud = !_stricmp(v, "Misaligned") ? 1 : !_stricmp(v, "Aligned") ? 2 : atoi(v);
    }
    if (g_betaComboHud < 0 || g_betaComboHud > 2) g_betaComboHud = 0;
    g_betaComboSplash = GetPrivateProfileIntA("Beta", "ComboHudSplash", 1, ini) ? 1 : 0;
    {
        static const char* k[4] = { "AttachScope", "AttachSilencer", "AttachGrenadeLauncher", "AttachExtendedMagazine" };
        for (int i = 0; i < 4; ++i) g_modAllow[i] = GetPrivateProfileIntA("Weapons", k[i], 1, ini) ? 1 : 0;
        g_blackColt = GetPrivateProfileIntA("Weapons", "BlackColt", 1, ini) ? 1 : 0;   // v0.89
        g_outfit = GetPrivateProfileIntA("Costume", "Outfit", 0, ini); if (g_outfit < 0 || g_outfit > 2) g_outfit = 0;   // v1.10
        g_pjOwn = GetPrivateProfileIntA("Costume", "PrisonJungleOwn", 1, ini) ? 1 : 0;   // v1.118
        g_coatLen = CoatLenFix(GetPrivateProfileIntA("Costume", "CoatLength", 0, ini));   // v1.163: CoatLenFix   // v1.155
        g_pcSkin = 0;   // v1.17: [Costume] PcSkin no longer read - the PC skins are costume folders (Costumes\PC skin - ...), live in any level
        int old = GetPrivateProfileIntA("Weapons", "M16LauncherIcon", 1, ini);   // v0.36 key, still read as the default
        g_hudM16GL = GetPrivateProfileIntA("Beta", "M16LauncherIcon", old, ini) ? 1 : 0;
        g_betaTargetIcon = GetPrivateProfileIntA("Beta", "TargetHostageIcon", 0, ini) ? 1 : 0;
        g_betaLifebar = GetPrivateProfileIntA("Beta", "Lifebar2004", 0, ini) ? 1 : 0;
        // v0.40: Developer page (console switches)
        g_devBigHead      = GetPrivateProfileIntA("Developer", "BigHead", 0, ini) ? 1 : 0;
        g_devNoRagdoll    = GetPrivateProfileIntA("Developer", "NoRagdolls", 0, ini) ? 1 : 0;   // v1.70
        g_devForceBW      = GetPrivateProfileIntA("Developer", "ForceBlackWhite", 0, ini) ? 1 : 0;
        g_walkTest        = (int)GetPrivateProfileIntA("Developer", "WalkKeyTest", 0, ini);     // v1.150
        g_walkEnabled     = (int)GetPrivateProfileIntA("Settings", "WalkKeyOn", 1, ini) ? 1 : 0;
        g_walkKeyVk       = (int)GetPrivateProfileIntA("Settings", "WalkKey", VK_LMENU, ini);
        { char b[32]; GetPrivateProfileStringA("Settings", "WalkTilt", "0.35", b, 32, ini); float f = (float)atof(b); if (f >= 0.2f && f <= 0.9f) g_walkTilt = f; }
        g_fakeStickTest   = (int)GetPrivateProfileIntA("Developer", "FakeStickTest", 0, ini);   // 1 = start after 8 s, N > 1 = after N s
        g_bwFilter        = (int)GetPrivateProfileIntA("Display", "BlackWhite", 0, ini); if (g_bwFilter < 0 || g_bwFilter > 2) g_bwFilter = 0;
        g_bwSlaughter     = (int)GetPrivateProfileIntA("Display", "BlackWhiteSlaughter", 1, ini); if (g_bwSlaughter < 0 || g_bwSlaughter > 2) g_bwSlaughter = 1;
        g_shadowDist      = (int)GetPrivateProfileIntA("Display", "ShadowDistance", 12, ini);   // v0.81
        g_frameCap        = (int)GetPrivateProfileIntA("Display", "FrameCap", 0, ini); if (g_frameCap < 0 || g_frameCap > 4) g_frameCap = 0;   // v1.167
#ifdef EC_RELEASE
        g_achOn           = 0;                                  // release: achievements are not part of this release
#else
        g_achOn           = GetPrivateProfileIntA("Achievements", "Enabled", 1, ini) ? 1 : 0;
        g_achTabShow      = GetPrivateProfileIntA("Achievements", "ShowTab", 1, ini) ? 1 : 0;   // v1.46 (temporary switch)
#endif
        g_envKillBlood    = GetPrivateProfileIntA("Gore", "EnvKillBlood", 1, ini) ? 1 : 0;      // v0.86 (hook kill always on)
        g_interKillScore  = (int)GetPrivateProfileIntA("Gameplay", "InterrogationKillScore", 0, ini); if (g_interKillScore < 0 || g_interKillScore > 3) g_interKillScore = 0;
        g_fxHalfPixel     = GetPrivateProfileIntA("Display", "EffectPixelFix", 1, ini) ? 1 : 0;
        g_slTileFix       = GetPrivateProfileIntA("Display", "SlaughterTileFix", 1, ini) ? 1 : 0;
        g_lineDiag        = GetPrivateProfileIntA("Developer", "LineDiag", 0, ini) ? 1 : 0;
        g_devPhotoRemote  = GetPrivateProfileIntA("Developer", "PhotoRemote", 0, ini) ? 1 : 0;
        g_devAlwaysGib    = GetPrivateProfileIntA("Developer", "AlwaysGib", 0, ini) ? 1 : 0;   // v0.74: off by default - its entry hooks break the Fusion Fix pattern scan (crash at start)
        g_devMenuPreview  = (int)GetPrivateProfileIntA("Developer", "MenuPreview", -99, ini);
        g_devInvuln       = GetPrivateProfileIntA("Developer", "Invulnerable", 0, ini) ? 1 : 0;
        g_devSlaughter    = GetPrivateProfileIntA("Developer", "SlaughterCheat", 0, ini) ? 1 : 0;
        g_devNoRespawn    = GetPrivateProfileIntA("Developer", "NoRespawn", 0, ini) ? 1 : 0;
        g_devUnlimitedEnv = GetPrivateProfileIntA("Developer", "UnlimitedEnvActions", 0, ini) ? 1 : 0;
        g_devOldReticle   = GetPrivateProfileIntA("Developer", "OldReticle", 0, ini) ? 1 : 0;
        g_devHudOff       = GetPrivateProfileIntA("Developer", "HudOff", 0, ini) ? 1 : 0;
        g_devLogBones     = GetPrivateProfileIntA("Developer", "LogBones", 0, ini) ? 1 : 0;
        g_devHudKey       = (int)GetPrivateProfileIntA("Developer", "HudToggle", 0, ini);
        if (g_devHudKey < 0 || g_devHudKey > 4) g_devHudKey = 0;
        { char hk[32]; GetPrivateProfileStringA("Developer", "HudToggleKey", "", hk, sizeof(hk), ini);
          Target t = ParseTarget(hk); g_devHudVk = t.kind == T_KEY ? t.value : 0; }
        g_devSongNames    = GetPrivateProfileIntA("Developer", "SongNames", 0, ini) ? 1 : 0;
        g_devCrouchToggle = GetPrivateProfileIntA("Developer", "CrouchToggle", 0, ini) ? 1 : 0;
        g_devZoomToggle   = GetPrivateProfileIntA("Developer", "ZoomToggle", 0, ini) ? 1 : 0;
        g_hudScaleIdx = (int)GetPrivateProfileIntA("Display", "HudSize", 0, ini);            // v0.43 (0 = Auto)
        if (g_hudScaleIdx < 0 || g_hudScaleIdx >= kHudScaleCount) g_hudScaleIdx = 0;
        g_resIdx = (int)GetPrivateProfileIntA("Display", "Resolution", 0, ini);
        if (g_resIdx < 0 || g_resIdx >= kResCount) g_resIdx = 0;
        g_resSaved = g_resIdx;
        ResolutionStartupCheck(ini);   // v0.43.1: a TV resolution must not stop the next handheld start
        { char pv[32];   // v0.49.2 photo mode options
          GetPrivateProfileStringA("Photo", "MoveSpeed", "1.2", pv, sizeof(pv), ini); g_photoMoveSpeed = (float)atof(pv);
          if (g_photoMoveSpeed < 0.2f || g_photoMoveSpeed > 6.0f) g_photoMoveSpeed = 1.2f;
          GetPrivateProfileStringA("Photo", "TurnSpeed", "1.0", pv, sizeof(pv), ini); g_photoTurnSpeed = (float)atof(pv);
          if (g_photoTurnSpeed < 0.2f || g_photoTurnSpeed > 3.0f) g_photoTurnSpeed = 1.0f;
          g_photoInvertY = (int)GetPrivateProfileIntA("Photo", "InvertY", 0, ini) ? 1 : 0;
          g_photoTrueFreeze = (int)GetPrivateProfileIntA("Photo", "Freeze", 1, ini) ? 1 : 0;      // v1.64
          g_photoPauseSounds = (int)GetPrivateProfileIntA("Photo", "PauseSounds", 1, ini) ? 1 : 0; // v1.148
          char pk[32] = "F9"; GetPrivateProfileStringA("Photo", "Key", "F9", pk, sizeof(pk), ini);   // v1.21
          for (char* c = pk; *c; ++c) if (*c == ';' || *c == ' ') { *c = 0; break; }
          Target t = ParseTarget(pk); g_photoKeyVk = t.kind == T_KEY ? t.value : 0;
          Log("photo mode: keyboard key %s", g_photoKeyVk ? pk : "none"); }
        { char sv[32]; GetPrivateProfileStringA("Developer", "Slowmo", "1.0", sv, sizeof(sv), ini);
          g_devSlowmo = (float)atof(sv); if (g_devSlowmo < 1.0f || g_devSlowmo > 4.0f) g_devSlowmo = 1.0f; }
        char v[32];
        GetPrivateProfileStringA("Beta", "LifebarSide", "-0.45", v, sizeof(v), ini); g_lbSide = (float)atof(v);
        GetPrivateProfileStringA("Beta", "LifebarDrop", "0.5", v, sizeof(v), ini); g_lbDrop = (float)atof(v);
    }
    Log("beta: dives %s, rifle door kick %s", g_betaDivesOn ? "2004" : "final", g_betaKickOn ? "on" : "off");
    if (!g_betaDivesOn && !g_betaKickOn) return;
    PatchCall(0x4198C4, (void*)Hook_TableOpen, 0x526F90);
    PatchCall(0x45FE35, (void*)Hook_TableOpen, 0x526F90);
    PatchCall(0x53282A, (void*)Hook_TableOpen, 0x526F90);
}

// Output matches the level-file coordinates, so the line can go straight into a level edit.
static int g_posLogCount = 0;
// v0.33: the controller layout the PC demo showed on its pause screen (pause_controller.tga, int-pause bank - retail
// ships it but never draws it). Menu action: shown full screen until A / B / Start.
// v0.33.2: retail never loads the bank that holds the picture (the PC demo exe loaded "int-pause.peg"), so the
// lookup gave the game's white stand-in texture. Load it with the game's bank loader 0x50C910 (name, 0, 0, -1, 1, 1, 0,
// as the main menu loads its banks) and unload it again with 0x50C8A0 (name, -1) when the picture closes.
static int g_layoutTex = -2;
static void ShowLayout()
{
    int ok = 0;
    __try { ok = ((int (__cdecl*)(const char*, int, int, int, int, int, int))0x50C910)("int-pause.peg", 0, 0, -1, 1, 1, 0); }
    __except (1) { ok = -1; }
    g_layoutTex = -2;                                     // look the picture up again after the load
    Log("layout: int-pause.peg load returned %d", ok);
    g_showLayout = true;
}
static void HideLayout()
{
    g_showLayout = false;
    if (g_pausePicLoaded) return;                         // v0.50.9: the pause screen still shows it
    g_layoutTex = -2;
    __try { ((void (__cdecl*)(const char*, int))0x50C8A0)("int-pause.peg", -1); } __except (1) {}
}
// v0.50.9: keep int-pause.peg loaded while paused in a level with the pause-screen picture on
static void PausePicBank(bool want)
{
    if (want == g_pausePicLoaded) return;
    g_pausePicLoaded = want;
    if (want) {
        int ok = 0;
        __try { ok = ((int (__cdecl*)(const char*, int, int, int, int, int, int))0x50C910)("int-pause.peg", 0, 0, -1, 1, 1, 0); }
        __except (1) { ok = -1; }
        g_layoutTex = -2;
        Log("pause screen picture: int-pause.peg load returned %d", ok);
    } else if (!g_showLayout) {
        g_layoutTex = -2;
        __try { ((void (__cdecl*)(const char*, int))0x50C8A0)("int-pause.peg", -1); } __except (1) {}
    }
}
static void LogPlayerPosition()
{
    float p[3] = {0, 0, 0}, r[9] = {0};
    DWORD e = 0;
    __try {
        e = *(volatile DWORD*)0x6B70FC;
        if (e) { memcpy(p, (const void*)(e + 0x1C), sizeof(p)); memcpy(r, (const void*)(e + 0x28), sizeof(r)); }
    } __except (1) { e = 0; }
    if (!e) { Log("position: player not found"); return; }
    ++g_posLogCount;
    Log("position #%d: pos %.3f %.3f %.3f | rot %.3f %.3f %.3f  %.3f %.3f %.3f  %.3f %.3f %.3f",
        g_posLogCount, p[0], p[1], p[2], r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[8]);
    // v0.80: also list the kill spots (Environment_Action, event type 0x33) the game created in this level, nearest
    // first - shows whether a spot added to a level file was loaded at all (Meat1 hook test)
    __try {
        int n = *(volatile int*)0x7EEED8;
        if (n < 0 || n > 8192) { Log("  kill spots: event list not readable"); return; }
        struct S { float d; DWORD ev; float x, y, z; int used, mx; } best[8]; int nb = 0, total = 0;
        for (int i = 0; i < n; ++i) {
            DWORD ev = ((volatile DWORD*)0x7EEEDC)[i];
            if (!ev || *(volatile int*)(ev + 0x48) != 0x33) continue;
            ++total;
            // the spot's position is at +0x7C (glow code 0x46AEA0 compares it with the player's +0x1C)
            float x = *(volatile float*)(ev + 0x7C), y = *(volatile float*)(ev + 0x80), z = *(volatile float*)(ev + 0x84);
            float d = sqrtf((x - p[0]) * (x - p[0]) + (y - p[1]) * (y - p[1]) + (z - p[2]) * (z - p[2]));
            S s = { d, ev, x, y, z, *(volatile int*)(ev + 0x58), *(volatile int*)(ev + 0x54) };
            int k = nb < 8 ? nb++ : 7;
            if (k == 7 && nb == 8 && best[7].d <= d) continue;
            best[k] = s;
            for (; k > 0 && best[k].d < best[k - 1].d; --k) { S t = best[k]; best[k] = best[k - 1]; best[k - 1] = t; }
        }
        Log("  kill spots in this level: %d%s", total, total ? " - nearest:" : "");
        typedef DWORD(__cdecl* EvFromHandle_t)(DWORD);
        for (int i = 0; i < nb; ++i) {
            // trigger zones that list this spot (glow 0x46AEA0 needs one that is on (+0x258 bit 0) with the player in it)
            int zones = 0, on = 0;
            DWORD hit[4] = { 0, 0, 0, 0 };                 // v0.83: the linked triggers, for the details line
            DWORD tr = *(volatile DWORD*)(0x7EFA08 + 0x238);
            for (int guard = 0; tr && tr != 0x7EFA08 && guard < 8192; ++guard, tr = *(volatile DWORD*)(tr + 0x238)) {
                int nl = *(volatile int*)(tr + 0x270); DWORD links = *(volatile DWORD*)(tr + 0x26C);
                for (int j = 0; j < nl && j < 64 && links; ++j) {
                    if (((volatile DWORD*)links)[j * 2 + 1] != 0) continue;
                    if (((EvFromHandle_t)0x4EF5C0)(((volatile DWORD*)links)[j * 2]) == best[i].ev) {
                        if (zones < 4) hit[zones] = tr;
                        ++zones; if (*(volatile BYTE*)(tr + 0x258) & 1) ++on; break;
                    }
                }
            }
            Log("    %.1f m  at %.2f %.2f %.2f  (used %d of %d)  trigger zones %d, on %d", best[i].d, best[i].x, best[i].y,
                best[i].z, best[i].used, best[i].mx, zones, on);
            // v0.83: why a spot does not glow. The glow (0x46AEA0) shows the nearest spot within 20 m whose trigger
            // has flag bit 0 and passes 0x4F8BD0(trigger, player, 1, 0, 0) - no zone test. Log what that check reads.
            if (i < 3) {
                DWORD pe = *(volatile DWORD*)0x6B70FC;
                for (int z = 0; z < zones && z < 4; ++z) {
                    DWORD q = hit[z]; char ok = -1;
                    __try { if (pe) ok = ((char (__cdecl*)(DWORD, DWORD, char, char, char))0x4F8BD0)(q, pe, 1, 0, 0); } __except (1) { ok = -2; }
                    Log("      trigger %08X: check %d | flags %08X type %d | uses %d / %d | +28C %d +290 %d +294 %d +2A0 %08X"
                        " | ev +AC %d +D4 %d | player +10 %d +268 %d +DC %d",
                        q, (int)ok, *(volatile DWORD*)(q + 0x258), *(volatile int*)(q + 0x25C),
                        *(volatile int*)(q + 0x24C), *(volatile int*)(q + 0x250), *(volatile int*)(q + 0x28C),
                        *(volatile int*)(q + 0x290), *(volatile int*)(q + 0x294), *(volatile DWORD*)(q + 0x2A0),
                        *(volatile int*)(best[i].ev + 0xAC), (int)*(volatile BYTE*)(best[i].ev + 0xD4),
                        pe ? *(volatile int*)(pe + 0x10) : -1, pe ? *(volatile int*)(pe + 0x268) : -1,
                        pe ? *(volatile int*)(pe + 0xDC) : -1);
                }
            }
        }
    } __except (1) { Log("  kill spots: could not be read"); }
}

// v0.49.6: "Save position" / "Load position" (Developer page) - skip the walk to a test spot. Same level only.
// The engine keeps 3 copies of an object's position: +0x1C (pos), +0xA8 (last frame's pos), +0x19C (physics pos; the
// mover 0x545820 writes +0x1C and +0x19C together); +0x28 = rotation 3x3; +0x3AC = velocity. Load writes all of them
// for the next frames (camera tick) so the move code cannot pull the player back. Saved in ExtendedCut.ini [Teleport].
static bool  g_tpHave = false;   // g_tpPos / g_tpRot / g_tpFrames: defined above FakeStickTick (v0.66)
static void TpIni(char* ini, size_t n) { snprintf(ini, n, "%s\\ExtendedCut.ini", g_dir); }
static void TeleportWrite()
{
    DWORD e = 0;
    __try {
        e = *(volatile DWORD*)0x6B70FC;
        if (!e) return;
        {   // v1.99b (rig): a human shield (+0x878 handle) moves along by the same step, so an environment kill can be
            // tested at the teleport spot (it stayed behind before)
            int sh = *(volatile int*)(e + 0x878); DWORD so = sh != -1 && sh ? ((DWORD (__cdecl*)(int))0x4A8D20)(sh) : 0;
            if (so && so != e && *(volatile int*)(so + 0x10) == 0) {
                float d[3]; for (int i = 0; i < 3; ++i) d[i] = g_tpPos[i] - *(volatile float*)(e + 0x1C + 4 * i);
                if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > 0.0001f) {
                    float np[3]; for (int i = 0; i < 3; ++i) np[i] = *(volatile float*)(so + 0x1C + 4 * i) + d[i];
                    memcpy((void*)(so + 0x1C), np, 12); memcpy((void*)(so + 0xA8), np, 12); memcpy((void*)(so + 0x19C), np, 12);
                    static int nl = 0; if (nl++ < 6) Log("teleport: shield %08X moved along", so);
                }
            }
        }
        memcpy((void*)(e + 0x1C), g_tpPos, 12);
        memcpy((void*)(e + 0xA8), g_tpPos, 12);
        memcpy((void*)(e + 0x19C), g_tpPos, 12);
        memcpy((void*)(e + 0x28), g_tpRot, 36);
        memset((void*)(e + 0x3AC), 0, 12);
    } __except (1) { g_tpFrames = 0; Log("teleport: write failed"); }
}
static void TeleportTick()
{
    if (g_tpFrames <= 0) return;
    TeleportWrite();
    if (--g_tpFrames == 0) {
        float p[3] = {0}; DWORD room = 0;
        __try { DWORD e = *(volatile DWORD*)0x6B70FC; if (e) { memcpy(p, (void*)(e + 0x1C), 12); room = *(DWORD*)(e + 0x98); } } __except (1) {}
        Log("teleport: done, now at %.3f %.3f %.3f (room %08X)", p[0], p[1], p[2], room);
    }
}
static void SavePosition()
{
    DWORD e = 0;
    __try {
        e = *(volatile DWORD*)0x6B70FC;
        if (e) { memcpy(g_tpPos, (void*)(e + 0x1C), 12); memcpy(g_tpRot, (void*)(e + 0x28), 36); }
    } __except (1) { e = 0; }
    if (!e) { Log("save position: player not found"); return; }
    g_tpHave = true;
    char ini[MAX_PATH], v[256]; TpIni(ini, sizeof(ini));
    snprintf(v, sizeof(v), "%.4f %.4f %.4f %.5f %.5f %.5f %.5f %.5f %.5f %.5f %.5f %.5f", g_tpPos[0], g_tpPos[1], g_tpPos[2],
             g_tpRot[0], g_tpRot[1], g_tpRot[2], g_tpRot[3], g_tpRot[4], g_tpRot[5], g_tpRot[6], g_tpRot[7], g_tpRot[8]);
    WritePrivateProfileStringA("Teleport", "Saved", v, ini);
    Log("save position: %s", v);
    Rumble(0.3f, 0.3f, 120, "position saved");
}
static void LoadPosition()
{
    if (g_tpDirty) { g_tpDirty = false; g_tpHave = false; }
    if (!g_tpHave) {
        char ini[MAX_PATH], v[256]; TpIni(ini, sizeof(ini));
        GetPrivateProfileStringA("Teleport", "Saved", "", v, sizeof(v), ini);
        float a[12];
        if (sscanf(v, "%f %f %f %f %f %f %f %f %f %f %f %f", &a[0], &a[1], &a[2], &a[3], &a[4], &a[5], &a[6], &a[7], &a[8],
                   &a[9], &a[10], &a[11]) == 12) { memcpy(g_tpPos, a, 12); memcpy(g_tpRot, a + 3, 36); g_tpHave = true; }
    }
    if (!g_tpHave) { Log("load position: nothing saved yet"); return; }
    Log("load position: moving to %.3f %.3f %.3f", g_tpPos[0], g_tpPos[1], g_tpPos[2]);
    TeleportWrite();
    g_tpFrames = 5;
    Rumble(0.5f, 0.5f, 150, "position loaded");
}

// ---- items
// ---------------------------------------------------------------- v0.68: achievements (notes\ACHIEVEMENTS_PLAN.md)
// 166 achievements from the PS2 RetroAchievements set (used with the set author's permission - credits). Unlocks are kept
// in ExtendedCut_achievements.ini next to the plugin ([Unlocked] A001 = date); the game save is never written.
// Tracked now: S story (level done) + G gold medal, read from the game's profile in memory, and K "all flashbacks".
// Profile = [0x667618]; per level (levels.tbl order) a 0x1C-byte record at +0x6F44: +0x6F44 times completed,
// +0x6F48 / +0x6F4C / +0x6F50 best score Easy / Normal / Hard (the "new medal" code 0x471AC0 compares these with the
// level's $Medal 1-3 at 0x742174 / 0x742178 / 0x74217C + level * 0x3B8; gold = Hard score >= $Medal 3, Hard only).
// The rest (E / C / P / H / X, comic covers) is "not tracked yet".
#include "achievements_table.h"
static void EnhStatus(const char* s);
static void EnhMarkDirty();   // v1.58
// v1.58: "Save as new kit" - the picked kit + the Mix parts picks -> Kits\Made in game\My kit N.json (the launcher's kit
// format: parts / skull / shirt / fit). The launcher sees it too. The new kit is picked right away, Mix parts cleared.
static std::string g_libSavedName;
static void NameEditOpen(const std::string& file, const std::string& group, const std::string& name, const char* prefill = nullptr);   // v1.62 / v1.106
static std::string LibKitJson(const LibKit* k, bool madeInGame)   // v1.71: shared by Save as new / Save over
{
    std::string js = "{\n \"parts\": {";
    bool first = true;
    for (size_t pi = 0; pi < g_libParts.size(); ++pi) {
        const LibPart& p = g_libParts[pi]; std::string style;
        if (pi < (size_t)kMixMax && g_mixSel[pi] > (int)p.styles.size()) continue;            // None
        if (pi < (size_t)kMixMax && g_mixSel[pi] > 0 && g_mixSel[pi] <= (int)p.styles.size()) style = p.styles[g_mixSel[pi] - 1];
        else for (auto& kp : k->parts) if (!_stricmp(kp.first.c_str(), p.folder.c_str())) style = kp.second;
        if (style.empty()) continue;
        js += std::string(first ? "\n" : ",\n") + "  " + JsonQ(p.folder) + ": " + JsonQ(style); first = false;
    }
    js += "\n }";
    double fit[8]; std::string skull = LibSkullNow(*k, fit), shirt = LibShirtNow(*k);
    if (!skull.empty()) {                       // v1.62: the path under Skulls (group folders too), like the launcher writes it
        std::string sd = LibJoin(g_libDir, "Skulls") + "\\", rel = skull.substr(skull.rfind('\\') + 1);
        if (skull.size() > sd.size() && !_strnicmp(skull.c_str(), sd.c_str(), sd.size())) rel = skull.substr(sd.size());
        for (auto& ch : rel) if (ch == '\\') ch = '/';
        js += ",\n \"skull\": " + JsonQ(rel);
    }
    if (!shirt.empty()) js += ",\n \"shirt\": " + JsonQ(shirt.substr(shirt.rfind('\\') + 1));
    js += ",\n \"fit\": {";
    for (int i = 0; i < 8; ++i) {
        char v[64];
        if (i == 5) snprintf(v, sizeof(v), ",\n  \"extend\": %s", fit[i] != 0 ? "true" : "false");
        else snprintf(v, sizeof(v), "%s\n  \"%s\": %g", i ? "," : "", kFitKeys[i], fit[i]);
        js += v;
    }
    js += "\n }";
    { int cl = g_mixCoat > 0 ? g_mixCoat - 1 : k->coatLen; if (cl >= 0) { char v[48]; snprintf(v, sizeof(v), ",\n \"coat_length\": %d", cl); js += v; } }   // v1.157
    js += madeInGame ? ",\n \"made_in_game\": true\n}\n" : "\n}\n";
    return js;
}
static void LibSaveKitAction()
{
    const LibKit* k = LibKitOf(g_costumeSel);
    if (!k) { EnhStatus("Pick a kit first"); return; }
    std::string dir = LibJoin(g_libDir, "Kits\\Made in game");
    CreateDirectoryW(LibW(dir).c_str(), nullptr);
    std::string name; char nb[32];
    for (int n = 1; n < 1000; ++n) { snprintf(nb, sizeof(nb), "My kit %d", n); if (!LibIsFile(LibJoin(dir, std::string(nb) + ".json"))) { name = nb; break; } }
    if (name.empty()) { EnhStatus("Too many kits in Made in game"); return; }
    std::string js = LibKitJson(k, true);
    std::string path = LibJoin(dir, name + ".json");
    std::string srcName = k->rel.substr(k->rel.find_last_of('/') == std::string::npos ? 0 : k->rel.find_last_of('/') + 1);   // v1.106
    if (!LibWrite(path, js.data(), js.size())) { EnhStatus("Could not save the kit (library folder read-only?)"); Log("costume: could not write %s", path.c_str()); return; }
    Log("costume: saved %s (kit %s + %d Mix parts change(s))", path.c_str(), k->display.c_str(), MixChanged());
    snprintf(g_costumeWanted, sizeof(g_costumeWanted), "Made in game / %s", name.c_str());
    MixReset(); g_costumeSel = 0; CostumeChanged(true);     // rescan picks the new kit by name (sel 0: the wanted name stays)
    g_libSavedName = name; EnhMarkDirty();                 // the new kit is written to the ini on close
    char m[96]; snprintf(m, sizeof(m), "Saved as  Made in game / %s - edit the name", name.c_str()); EnhStatus(m);
    NameEditOpen(path, "Made in game", name, srcName.c_str());   // v1.106: starts as the kit it came from (edit it)
}
// v1.71 (user, Nov 24): "Save over this kit" - the Mix parts picks written INTO the picked kit's own file. Press twice
// (confirm within 4 s). ONE rolling backup per kit: <kit>.json.bak (and <kit>.shirt.png.bak when the skull / shirt
// changed, so the launcher's saved shirt picture is not used any more) - replaced on every later save, so nothing
// piles up; the game and the launcher only read .json / .shirt.png. The kit stays picked, Mix parts cleared.
static int g_overKitSel = -1; static DWORD g_overAt = 0;
static void LibOverwriteKitAction()
{
    const LibKit* k = LibKitOf(g_costumeSel);
    if (!k) { EnhStatus("Pick a kit first"); return; }
    if (!MixChanged()) { EnhStatus("No Mix parts changes to save"); return; }
    DWORD now = GetTickCount();
    if (g_overKitSel != g_costumeSel || now - g_overAt > 4000) {
        g_overKitSel = g_costumeSel; g_overAt = now;
        char m[160]; snprintf(m, sizeof(m), "Press again to replace %s", k->display.c_str()); EnhStatus(m);
        return;
    }
    g_overKitSel = -1;
    bool madeInGame = !_strnicmp(k->rel.c_str(), "Made in game/", 13);
    std::string js = LibKitJson(k, madeInGame), file = k->file, display = k->display;
    std::string rel = k->rel, grp, shortName = rel;                       // v1.106: for the name box below
    { size_t sl = rel.find_last_of('/'); if (sl != std::string::npos) { grp = rel.substr(0, sl); shortName = rel.substr(sl + 1); } }
    std::string grpShown; for (char ch : grp) grpShown += ch == '/' ? std::string(" / ") : std::string(1, ch);
    std::string shirtPng = file.substr(0, file.size() - 5) + ".shirt.png";
    CopyFileW(LibW(file).c_str(), LibW(file + ".bak").c_str(), FALSE);
    if ((g_mixSkull || g_mixShirt) && LibIsFile(shirtPng))
        MoveFileExW(LibW(shirtPng).c_str(), LibW(shirtPng + ".bak").c_str(), MOVEFILE_REPLACE_EXISTING);
    if (!LibWrite(file, js.data(), js.size())) { EnhStatus("Could not save the kit (library folder read-only?)"); Log("costume: could not overwrite %s", file.c_str()); return; }
    Log("costume: kit %s overwritten with %d Mix parts change(s) (backup %s.bak)", display.c_str(), MixChanged(), file.c_str());
    snprintf(g_costumeWanted, sizeof(g_costumeWanted), "%s", display.c_str());
    MixReset(); g_costumeSel = 0; CostumeChanged(true);     // rescan picks the same kit by name
    EnhMarkDirty();
    char m[160]; snprintf(m, sizeof(m), "Saved over %s - Done keeps the name, or edit it", display.c_str()); EnhStatus(m);
    NameEditOpen(file, grpShown, shortName);                // v1.106: the kit's own name, ready to edit
}
// v1.59: "More parts" fold inside Mix parts (teeth, hair, strap, holsters - user: they hardly change)
static int  g_mixMoreOpen = 0;
static char g_mixMoreLabel[48] = "+ More parts";
static void MixMoreLabel()
{
    int c = 0; for (auto& p : g_libParts) if (p.minor) ++c;
    if (g_mixMoreOpen) snprintf(g_mixMoreLabel, sizeof(g_mixMoreLabel), "- More parts");
    else snprintf(g_mixMoreLabel, sizeof(g_mixMoreLabel), "+ More parts (%d)", c);
}
static void MixMoreAction() { g_mixMoreOpen = !g_mixMoreOpen; MixMoreLabel(); EnhMarkDirty(); }

// ---- v1.62: kit names typed in the game (user: "Save as new kit" names were "My kit N" only). A name box over the
// menu: keyboard typing (WM_CHAR from the game window, also Steam + X on the Deck when it types into the game) or the
// on-screen keyboard with the controller. Renames Kits\<group>\<name>.json (+ .shirt.png); the game picks it by name.
static bool g_nameEdit = false, g_nameFresh = false, g_nameShift = false;
static char g_nameBuf[44];
static std::string g_nameFile, g_nameGroup, g_nameOld;
static int g_oskSel = 0;
static SRWLOCK g_nameLock = SRWLOCK_INIT;
static char g_nameQ[64]; static int g_nameQn = 0;     // chars from the window procedure (8 = delete, 13 = done, 27 = cancel)
static const char* kOskRows[4] = { "QWERTYUIOP", "ASDFGHJKL-", "ZXCVBNM,.'", "1234567890" };
static const char* kOskWide[5] = { "Shift", "Space", "Delete", "Done", "Cancel" };
static void NameQueue(char c)
{
    AcquireSRWLockExclusive(&g_nameLock);
    if (g_nameQn < (int)sizeof(g_nameQ)) g_nameQ[g_nameQn++] = c;
    ReleaseSRWLockExclusive(&g_nameLock);
}
// v1.106 (user: "can the keyboard be prefilled with the same name as the existing kit to make it easy to edit the
// name instead of having to type or retype the name"): the shown name is EDITED now - keys add at the end, Delete
// takes the last letter (before, the first key wiped the whole name). prefill = the text shown (default: the name).
static void NameEditOpen(const std::string& file, const std::string& group, const std::string& name, const char* prefill)
{
    g_nameFile = file; g_nameGroup = group; g_nameOld = name;
    const char* shown = prefill && *prefill ? prefill : name.c_str();
    strncpy(g_nameBuf, shown, sizeof(g_nameBuf) - 1); g_nameBuf[sizeof(g_nameBuf) - 1] = 0;
    g_nameFresh = false; g_nameShift = false; g_oskSel = 0;
    AcquireSRWLockExclusive(&g_nameLock); g_nameQn = 0; ReleaseSRWLockExclusive(&g_nameLock);
    g_nameEdit = true;
    Log("costume: name box open for %s", file.c_str());
}
static void NameType(char c)
{
    if (c < 32 || c > 126 || strchr("\\/:*?\"<>|", c)) return;
    if (g_nameFresh) { g_nameBuf[0] = 0; g_nameFresh = false; }      // the first key replaces the suggested name
    size_t n = strlen(g_nameBuf);
    if (n + 1 >= sizeof(g_nameBuf) || (c == ' ' && (n == 0 || g_nameBuf[n - 1] == ' '))) return;
    g_nameBuf[n] = c; g_nameBuf[n + 1] = 0;
}
static void NameDelete()
{
    if (g_nameFresh) { g_nameBuf[0] = 0; g_nameFresh = false; return; }
    size_t n = strlen(g_nameBuf); if (n) g_nameBuf[n - 1] = 0;
}
static void NameEditDone()
{
    std::string nm = g_nameBuf;
    while (!nm.empty() && (nm.back() == ' ' || nm.back() == '.')) nm.pop_back();
    while (!nm.empty() && nm[0] == ' ') nm.erase(0, 1);
    if (nm.empty()) { EnhStatus("Type a name first"); return; }
    g_nameEdit = false;
    if (nm == g_nameOld) { EnhStatus("Name kept"); return; }
    std::string dir = g_nameFile.substr(0, g_nameFile.find_last_of('\\'));
    std::string to = LibJoin(dir, nm + ".json");
    if (LibIsFile(to) && _stricmp(to.c_str(), g_nameFile.c_str())) { g_nameEdit = true; EnhStatus("A kit with that name exists - type another"); return; }
    if (!MoveFileW(LibW(g_nameFile).c_str(), LibW(to).c_str())) {
        Log("costume: rename %s -> %s failed (%lu)", g_nameFile.c_str(), to.c_str(), GetLastError());
        EnhStatus("Could not rename the kit"); return;
    }
    std::string s0 = g_nameFile.substr(0, g_nameFile.size() - 5) + ".shirt.png", s1 = LibJoin(dir, nm + ".shirt.png");
    if (LibIsFile(s0)) MoveFileW(LibW(s0).c_str(), LibW(s1).c_str());
    Log("costume: kit renamed %s -> %s", g_nameFile.c_str(), to.c_str());
    snprintf(g_costumeWanted, sizeof(g_costumeWanted), "%s%s%s", g_nameGroup.c_str(), g_nameGroup.empty() ? "" : " / ", nm.c_str());
    std::string sk, sh, parts = MixNames(&sk, &sh);        // Mix picks stay with the renamed kit
    g_costumeSel = 0; CostumeScan(); MixFromNames(parts, sk, sh); LibRefresh();
    EnhMarkDirty();
    char m[96]; snprintf(m, sizeof(m), "Named  %s", g_costumeWanted); EnhStatus(m);
}
static void NameOskPress()
{
    if (g_oskSel < 40) { char c = kOskRows[g_oskSel / 10][g_oskSel % 10];
        if (c >= 'A' && c <= 'Z') {                     // capital at the start of a word, Shift flips it once
            size_t n = g_nameFresh ? 0 : strlen(g_nameBuf);
            bool cap = n == 0 || g_nameBuf[n - 1] == ' '; if (g_nameShift) cap = !cap;
            if (!cap) c = (char)(c - 'A' + 'a');
            g_nameShift = false;
        }
        NameType(c); return; }
    switch ((g_oskSel - 40) / 2) {
    case 0: g_nameShift = !g_nameShift; break;
    case 1: NameType(' '); break;
    case 2: NameDelete(); break;
    case 3: NameEditDone(); break;
    default: g_nameEdit = false; EnhStatus("Name not changed"); break;
    }
}
// called from EnhUpdate while the name box is open: true = the frame's input was used
static bool NameEditUpdate(const bool* edge, const bool* dirPulse)
{
    char q[64]; int qn;
    AcquireSRWLockExclusive(&g_nameLock); qn = g_nameQn; memcpy(q, g_nameQ, qn); g_nameQn = 0; ReleaseSRWLockExclusive(&g_nameLock);
    if (qn) g_kbUsed = true;
    if (edge[P_SOUTH] || edge[P_EAST] || edge[P_WEST] || edge[P_START]) g_kbUsed = false;
    for (int i = 0; i < qn && g_nameEdit; ++i) {
        if (q[i] == 8) NameDelete();
        else if (q[i] == 13) NameEditDone();
        else if (q[i] == 27) { g_nameEdit = false; EnhStatus("Name not changed"); }
        else NameType(q[i]);
    }
    if (!g_nameEdit) return true;
    int r = g_oskSel < 40 ? g_oskSel / 10 : 4, c = g_oskSel < 40 ? g_oskSel % 10 : (g_oskSel - 40);
    if (dirPulse[0]) r = (r + 4) % 5;
    if (dirPulse[1]) r = (r + 1) % 5;
    if (dirPulse[2]) c = r == 4 ? (c / 2 * 2 + 8) % 10 : (c + 9) % 10;
    if (dirPulse[3]) c = r == 4 ? (c / 2 * 2 + 2) % 10 : (c + 1) % 10;
    g_oskSel = r == 4 ? 40 + c / 2 * 2 : r * 10 + c;
    if (edge[P_SOUTH]) NameOskPress();
    else if (edge[P_EAST]) NameDelete();
    else if (edge[P_WEST]) NameType(' ');
    else if (edge[P_START]) NameEditDone();
    return true;
}
static void LibRenameKitAction()
{
    const LibKit* k = LibKitOf(g_costumeSel);
    if (!k) { EnhStatus("Pick a kit first"); return; }
    std::string rel = k->rel, grp, nm = rel;
    size_t s = rel.find_last_of('/');
    if (s != std::string::npos) { grp = rel.substr(0, s); nm = rel.substr(s + 1); }
    std::string g2;                                                         // display group: "a / b"
    for (size_t i = 0; i < grp.size(); ++i) g2 += grp[i] == '/' ? std::string(" / ") : std::string(1, grp[i]);
    NameEditOpen(k->file, g2, nm);
}
static void AchRefreshRows();
static bool g_achGot[kAchCount];
static bool g_achLoaded = false, g_achFirstRun = false;
static int  g_achQueue[16], g_achQN = 0;
static DWORD g_achShowAt = 0;
static int  g_achShowing = -1, g_achSummary = 0;
static void AchPath(char* p) { snprintf(p, MAX_PATH, "%s\\ExtendedCut_achievements.ini", g_dir); }
static bool AchTracked(const AchDef& a) { return a.kind == 'S' || a.kind == 'G' || (a.kind == 'K' && strstr(a.desc, "flashback")); }
static void AchLoad()
{
    char p[MAX_PATH]; AchPath(p);
    g_achFirstRun = GetFileAttributesA(p) == INVALID_FILE_ATTRIBUTES;
    int n = 0;
    for (int i = 0; i < kAchCount; ++i) {
        char k[8], v[40]; snprintf(k, sizeof(k), "A%03d", i + 1);
        GetPrivateProfileStringA("Unlocked", k, "", v, sizeof(v), p);
        g_achGot[i] = v[0] != 0; if (g_achGot[i]) ++n;
    }
    g_achLoaded = true;
    Log("achievements: %d of %d unlocked%s", n, kAchCount, g_achFirstRun ? " (first run - earlier progress unlocks quietly)" : "");
}
static void AchUnlock(int i, bool quiet)
{
    if (i < 0 || i >= kAchCount || g_achGot[i]) return;
    g_achGot[i] = true;
    char p[MAX_PATH]; AchPath(p);
    SYSTEMTIME t; GetLocalTime(&t);
    char k[8], v[48]; snprintf(k, sizeof(k), "A%03d", i + 1);
    snprintf(v, sizeof(v), "%04d-%02d-%02d %02d:%02d%s", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, quiet ? " (earlier progress)" : "");
    WritePrivateProfileStringA("Unlocked", k, v, p);
    Log("achievement %s: \"%s\" (%d) - %s%s", k, kAch[i].title, kAch[i].points, kAch[i].desc, quiet ? " [earlier progress]" : "");
    if (quiet) { ++g_achSummary; return; }
    if (g_achQN < 16) g_achQueue[g_achQN++] = i;
}
static int AchFind(char kind, int level)
{
    for (int i = 0; i < kAchCount; ++i) if (kAch[i].kind == kind && kAch[i].level == level) return i;
    return -1;
}
// Profile name: the .pun file starts "01 00 00 00 | f0 74 00 00 | 20 00 02 00 | name"; in memory the profile struct
// is the file from offset 8 on (the medal code's +0x6F44 = file 0x6F4C), so the name is at +4.
static bool AchProfileName(DWORD prof, char* out, int n)
{
    out[0] = 0;
    const char* s = (const char*)(prof + 4);
    int i = 0;
    for (; i < n - 1 && i < 31 && s[i]; ++i) { if ((BYTE)s[i] < 0x20 || (BYTE)s[i] > 0x7E) { out[0] = 0; return false; } out[i] = s[i]; }
    out[i] = 0;
    return i > 0;
}
static void AchTick()
{
    static DWORD last = 0;
    static char lastProf[40] = "";
    if (!g_achOn) return;
    if (!g_achLoaded) AchLoad();
    if (GetTickCount() - last < 1000) return;
    last = GetTickCount();
    bool quiet = false;
    char ini[MAX_PATH]; AchPath(ini);
    char name[40] = "";
    __try {
        DWORD prof = *(volatile DWORD*)0x667618;
        if (prof && AchProfileName(prof, name, sizeof(name))) {
            // first time this profile is seen: what it already earned unlocks quietly (one summary pop-up)
            char seen[8]; GetPrivateProfileStringA("Profiles", name, "", seen, sizeof(seen), ini);
            quiet = seen[0] == 0;
            if (strcmp(name, lastProf)) { strncpy(lastProf, name, sizeof(lastProf) - 1); Log("achievements: profile \"%s\"%s", name, quiet ? " - first time, earlier progress unlocks quietly" : ""); }
            for (int L = 0; L < 16; ++L) {
                const volatile int* r = (const volatile int*)(prof + 0x6F44 + L * 0x1C);   // L = levels.tbl index
                int done = r[0], hard = r[3];
                if (done < 0 || done > 100000) continue;               // not a profile (yet)
                if (done > 0) AchUnlock(AchFind('S', L), quiet);
                int gold = *(volatile int*)(0x74217C + L * 0x3B8);
                if (done > 0 && gold > 0 && hard >= gold) AchUnlock(AchFind('G', L), quiet);
            }
        }
        DWORD pl = *(volatile DWORD*)0x7CF804;
        if (pl && name[0]) {                                          // all flashbacks: every id the levels use is seen
            bool all = true; int need = 0;
            for (int L = 0; L < 16 && all; ++L)
                for (int s = 0; s < 2; ++s) {
                    int id = *(volatile int*)(0x7421B0 + L * 0x3B8 + s * 4);
                    if (id < 0 || id > 23) continue;
                    ++need;
                    if (*(volatile BYTE*)(pl + 0x3C + id) == 0) { all = false; break; }
                }
            if (all && need > 0)
                for (int i = 0; i < kAchCount; ++i) if (kAch[i].kind == 'K' && strstr(kAch[i].desc, "flashback")) AchUnlock(i, quiet);
        }
    } __except (1) {}
    if (quiet && name[0]) {                                           // this profile is checked: from now on, pop-ups
        WritePrivateProfileStringA("Profiles", name, "1", ini);
        if (g_achSummary > 0) Log("achievements: %d unlocked from earlier progress", g_achSummary);
    }
    AchRefreshRows();
}
// menu page "Achievements": one row per level (+ whole game) - label = counts, help = the next one to get
static char g_achRowLabel[18][72], g_achRowHelp[18][220];
static void AchRefreshRows()
{
    int tot = 0, totGot = 0, pts = 0, ptsGot = 0;
    for (int i = 0; i < kAchCount; ++i) { ++tot; pts += kAch[i].points; if (g_achGot[i]) { ++totGot; ptsGot += kAch[i].points; } }
    snprintf(g_achRowLabel[0], 72, "Total %d / %d  (%d / %d points)", totGot, tot, ptsGot, pts);
    snprintf(g_achRowHelp[0], 220, "Go down to a level, then left / right to see each of its achievements. Tracked so far: level done, gold medal, all flashbacks - the rest come in later versions");
    for (int L = -1; L < 16; ++L) {
        int row = L < 0 ? 17 : L + 1, n = 0, got = 0, nextI = -1;
        for (int i = 0; i < kAchCount; ++i) if (kAch[i].level == L) {
            ++n; if (g_achGot[i]) ++got;
            else if (nextI < 0 || (AchTracked(kAch[i]) && !AchTracked(kAch[nextI]))) nextI = i;
        }
        snprintf(g_achRowLabel[row], 72, "%s  %d / %d", L < 0 ? "Whole game" : kAchLevelNames[L], got, n);
        if (nextI < 0) snprintf(g_achRowHelp[row], 220, "All done!");
        else snprintf(g_achRowHelp[row], 220, "Next: %s - %s%s", kAch[nextI].title, kAch[nextI].desc, AchTracked(kAch[nextI]) ? "" : " (not tracked yet)");
    }
}
template <int L> static void AchRowAct()
{
    int got = 0, n = 0; char m[96];
    for (int i = 0; i < kAchCount; ++i) if (kAch[i].level == L) { ++n; if (g_achGot[i]) ++got; }
    snprintf(m, sizeof(m), "%s: %d of %d unlocked", L < 0 ? "Whole game" : kAchLevelNames[L], got, n);
    EnhStatus(m);
}
static void AchRowTotal() { AchRefreshRows(); EnhStatus("Unlocks are saved in ExtendedCut_achievements.ini (next to the plugin)"); }
// v0.72: two screens. The Achievements tab = one row per level with its count; A on a level opens that LEVEL PAGE
// (g_achDetail = level): every achievement with a status column, up / down picks one, its description is shown under
// the list, left / right = previous / next level, A or B = back to the level list.
static int g_achPick[18];
static int g_achDetail = -2;                              // -2 = level list, -1..15 = that level's page
static int AchRowLevel(const char* label)               // -1..15 = level row, -2 = not an achievement level row
{
    for (int r = 1; r < 18; ++r) if (label == g_achRowLabel[r]) return r == 17 ? -1 : r - 1;
    return -2;
}
static int AchOfLevel(int L, int* out, int max)
{
    int n = 0;
    for (int i = 0; i < kAchCount && n < max; ++i) if (kAch[i].level == L) out[n++] = i;
    return n;
}
static int AchRowOf(int L) { return L < 0 ? 17 : L + 1; }
static void AchPickMove(int L, int d)
{
    int ids[40]; int n = AchOfLevel(L, ids, 40); if (n <= 0) return;
    int& k = g_achPick[AchRowOf(L)];
    k = ((k + d) % n + n) % n;
}
static void AchHelpFor(int L, char* buf, int sz)
{
    int ids[40]; int n = AchOfLevel(L, ids, 40);
    if (n <= 0) { snprintf(buf, sz, "No achievements here"); return; }
    int k = g_achPick[AchRowOf(L)]; if (k < 0 || k >= n) k = 0;
    const AchDef& a = kAch[ids[k]];
    snprintf(buf, sz, "%d of %d: %s (%d points) - %s. %s%s   Left / right: next one", k + 1, n, a.title, a.points, a.desc,
             g_achGot[ids[k]] ? "GOT IT" : "Not yet",
             (!g_achGot[ids[k]] && !AchTracked(a)) ? " (not tracked yet - comes in a later version)" : "");
}
enum { EK_FLOAT, EK_INT, EK_BOOL, EK_TOGGLE, EK_STYLE, EK_ACTION, EK_BIND, EK_BIND_HOSTAGE, EK_HEADER };
struct EnhItem {
    int page; const char* label; int kind; void* ptr;
    float lo, hi, step; int dec;
    const char* section; const char* key; const char* help;
    int pad = -1;                  // v0.22: the pad button of a binding row (its icon is drawn before the name)
};
// v0.56: 5 tabs (+ Cheats & Debug with Developer mode on); sections fold open / closed
// v1.16: + "Costume" (page 5, user: its own tab, before Achievements; last tab in the release where Achievements is hidden)
// v1.38 (user): Cheats & Debug moved before Costume and shown by default again (Developer mode on by default)
static const char* kEnhPages[] = { "Controls", "Gameplay", "Gore", "HUD & Display", "Restored content", "Cheats & Debug", "Costume", "Achievements" };
static const int kEnhPageCount = 8;
static int g_devMode = 1;                 // [Enhancements] DeveloperMode: shows the Cheats & Debug tab (v1.38: on by default)

// v0.22 in-game rebinding: what a pad button can do = which PC key / mouse input it sends. The names are the
// game's default PC bindings (as in the ini comments); if you changed a key in the game's own controls menu
// the name can be wrong, but the button still sends the key shown in the help line.
struct PadAction { const char* label; const char* token; const char* keyName; Target t; };
static PadAction kActions[] = {
    { "Nothing",                     "NONE",      "nothing" },
    { "Fire",                        "MOUSE1",    "left mouse button" },
    { "Alt fire / throw",            "MOUSE2",    "right mouse button" },
    { "Left-hand fire / throw held", "Z",         "key Z" },
    { "Use / grab / interrogate",    "E",         "key E" },
    { "Quick kill",                  "Q",         "key Q" },
    { "Pick up weapon / item",       "G",         "key G" },
    { "Slaughter mode",              "TAB",       "Tab" },
    { "Crouch",                      "C",         "key C" },
    { "Fine aim (zoom)",             "F",         "key F" },
    { "Jump / dodge",                "SPACE",     "Space" },
    { "Reload",                      "R",         "key R" },
    { "Knock out / toss shield",     "N",         "key N" },
    { "Pistol",                      "1",         "key 1" },
    { "Rifle",                       "2",         "key 2" },
    { "Holster",                     "H",         "key H" },
    { "Next weapon",                 "T",         "key T" },
    { "Help",                        "J",         "key J (HelpKey)" },
    { "Mouse wheel up",              "WHEELUP",   "mouse wheel up" },
    { "Mouse wheel down",            "WHEELDOWN", "mouse wheel down" },
    { "Middle mouse button",         "MOUSE3",    "middle mouse button" },
    { "In-game menu",                "ESCAPE",    "Escape" },
    { "Move forward",                "W",         "key W" },
    { "Move back",                   "S",         "key S" },
    { "Step left",                   "A",         "key A" },
    { "Step right",                  "D",         "key D" },
};
static const int kActionCount = (int)(sizeof(kActions) / sizeof(kActions[0]));
static void InitActions() { for (auto& a : kActions) a.t = ParseTarget(a.token); }
static int ActionOf(const Target& t)
{
    for (int i = 0; i < kActionCount; ++i)
        if (kActions[i].t.kind == t.kind && (t.kind == T_NONE || kActions[i].t.value == t.value)) return i;
    return -1;                                     // something else from the ini - shown as "Other", kept
}
static bool SameTarget(const Target& a, const Target& b) { return a.kind == b.kind && (a.kind == T_NONE || a.value == b.value); }
static const char* kStyleShow[] = { "Keyboard", "Xbox", "PlayStation", "Steam Deck", "Auto" };
static void GorePresetOriginal(); static void GorePresetRecommended(); static void GorePresetMaximum();   // v0.52
static int g_presetShown = 0;   // v1.40: display only (EnhValueText shows PresetActive())
static const EnhItem kEnh[] = {
    { 0, "Camera", EK_HEADER, nullptr, 0, 0, 0, 0, nullptr, nullptr, nullptr },
    { 0, "Look sensitivity",      EK_FLOAT, &g_cfg.lookScale, 0.10f, 3.0f, 0.01f, 2, "Settings", "LookSensitivity", "Right-stick camera speed (1.00 = your LookSensitivityX / Y)" },
    { 0, "Invert up/down",        EK_BOOL,  &g_cfg.invertY, 0, 1, 1, 0, "Settings", "InvertY", "Right stick up looks down" },
    { 0, "Triggers and buttons", EK_HEADER, nullptr, 0, 0, 0, 0, nullptr, nullptr, nullptr },
    { 0, "Trigger threshold",     EK_FLOAT, &g_cfg.triggerThreshold, 0.05f, 0.95f, 0.05f, 2, "Settings", "TriggerThreshold", "How far a trigger must be pulled to count" },
    { 0, "Crouch: press to toggle", EK_TOGGLE, &g_devCrouchToggle, 0, 1, 1, 0, "Developer", "CrouchToggle", "On = crouch button toggles crouching instead of holding (console toggle_crouch_mode)" },
    { 0, "Aim zoom: press to toggle", EK_TOGGLE, &g_devZoomToggle, 0, 1, 1, 0, "Developer", "ZoomToggle", "On = zoom button toggles instead of holding (console toggle_zoom_mode)" },
    { 0, "Console aim assist",    EK_TOGGLE, &g_aimAssist, 0, 1, 1, 0, "Settings", "AimAssist", "Like the Xbox / PS2: aim slows on an enemy, follows him a little, faster turning at full tilt. Works right away" },
    { 0, "Keyboard walk key",     EK_TOGGLE, &g_walkEnabled, 0, 1, 1, 0, "Settings", "WalkKeyOn", "Hold Left Alt (ini WalkKey) + W A S D / arrows to walk instead of run, like the half-pushed stick" },
    { 0, "Walk speed",            EK_FLOAT, &g_walkTilt, 0.25f, 0.85f, 0.05f, 2, "Settings", "WalkTilt", "How far the walk key tilts the stick (0.35 = slow walk, 0.45 = light jog; higher = faster)" },
    { 0, "Interrogation", EK_HEADER, nullptr, 0, 0, 0, 0, nullptr, nullptr, nullptr },
    { 0, "Console stick (like PS2)", EK_TOGGLE, &g_cfg.consoleStick, 0, 1, 1, 0, "Settings", "InterrogationConsoleStick", "Stick position = force, like the Xbox / PS2. Off = old mouse-style force" },
    { 0, "Left stick too",        EK_TOGGLE, &g_cfg.interrogationLeftStick, 0, 1, 1, 0, "Settings", "InterrogationLeftStick", "Like the Xbox: either stick works, the one moved last wins" },
    { 0, "Rumble", EK_HEADER, nullptr, 0, 0, 0, 0, nullptr, nullptr, nullptr },
    { 0, "Rumble",                EK_TOGGLE, &g_cfg.rumble, 0, 1, 1, 0, "Rumble", "Enabled", "All rumble on / off (details in ExtendedCut.ini [Rumble])" },
    { 0, "Strength",              EK_FLOAT, &g_cfg.rumbleStrength, 0, 2, 0.1f, 1, "Rumble", "Strength", "Scales every rumble (try 0.6 if it is too strong)" },
    { 0, "Button prompts", EK_HEADER, nullptr, 0, 0, 0, 0, nullptr, nullptr, nullptr },
    { 0, "Button prompts",        EK_STYLE, &g_cfg.promptStyle, 0, 4, 1, 0, "Prompts", "Style", "Icons and the matching stick picture; Keyboard = key names and W/A/S/D" },
    { 0, "Button layout", EK_HEADER, nullptr, 0, 0, 0, 0, nullptr, nullptr, nullptr },
    { 0, "A", EK_BIND, &g_cfg.map[P_SOUTH], 0, 0, 0, 0, "Buttons", "A", nullptr, P_SOUTH },
    { 0, "B", EK_BIND, &g_cfg.map[P_EAST], 0, 0, 0, 0, "Buttons", "B", nullptr, P_EAST },
    { 0, "X", EK_BIND, &g_cfg.map[P_WEST], 0, 0, 0, 0, "Buttons", "X", nullptr, P_WEST },
    { 0, "Y", EK_BIND, &g_cfg.map[P_NORTH], 0, 0, 0, 0, "Buttons", "Y", nullptr, P_NORTH },
    { 0, "LB", EK_BIND, &g_cfg.map[P_LB], 0, 0, 0, 0, "Buttons", "LB", nullptr, P_LB },
    { 0, "RB", EK_BIND, &g_cfg.map[P_RB], 0, 0, 0, 0, "Buttons", "RB", nullptr, P_RB },
    { 0, "LT", EK_BIND, &g_cfg.map[P_LT], 0, 0, 0, 0, "Buttons", "LT", nullptr, P_LT },
    { 0, "RT", EK_BIND, &g_cfg.map[P_RT], 0, 0, 0, 0, "Buttons", "RT", nullptr, P_RT },
    { 0, "L3", EK_BIND, &g_cfg.map[P_L3], 0, 0, 0, 0, "Buttons", "L3", nullptr, P_L3 },
    { 0, "R3", EK_BIND, &g_cfg.map[P_R3], 0, 0, 0, 0, "Buttons", "R3", nullptr, P_R3 },
    { 0, "Back", EK_BIND, &g_cfg.map[P_BACK], 0, 0, 0, 0, "Buttons", "Back", nullptr, P_BACK },
    { 0, "D-pad up", EK_BIND, &g_cfg.map[P_DUP], 0, 0, 0, 0, "Buttons", "DpadUp", nullptr, P_DUP },
    { 0, "D-pad down", EK_BIND, &g_cfg.map[P_DDOWN], 0, 0, 0, 0, "Buttons", "DpadDown", nullptr, P_DDOWN },
    { 0, "D-pad left", EK_BIND, &g_cfg.map[P_DLEFT], 0, 0, 0, 0, "Buttons", "DpadLeft", nullptr, P_DLEFT },
    { 0, "D-pad right", EK_BIND, &g_cfg.map[P_DRIGHT], 0, 0, 0, 0, "Buttons", "DpadRight", nullptr, P_DRIGHT },
    { 0, "While holding a hostage", EK_HEADER, nullptr, 0, 0, 0, 0, nullptr, nullptr, nullptr },
    { 0, "LB", EK_BIND_HOSTAGE, &g_cfg.hostageMap[P_LB], 0, 0, 0, 0, "Hostage", "LB", nullptr, P_LB },   // console: Reload
    { 0, "LT", EK_BIND_HOSTAGE, &g_cfg.hostageMap[P_LT], 0, 0, 0, 0, "Hostage", "LT", nullptr, P_LT },   // console: Toss the enemy
    { 0, "RT", EK_BIND_HOSTAGE, &g_cfg.hostageMap[P_RT], 0, 0, 0, 0, "Hostage", "RT", nullptr, P_RT },   // console: Fire
    { 0, "A", EK_BIND_HOSTAGE, &g_cfg.hostageMap[P_SOUTH], 0, 0, 0, 0, "Hostage", "A", nullptr, P_SOUTH },   // console: Interrogate
    { 0, "X", EK_BIND_HOSTAGE, &g_cfg.hostageMap[P_WEST], 0, 0, 0, 0, "Hostage", "X", nullptr, P_WEST },   // console: Quick kill
    { 0, "Y", EK_BIND_HOSTAGE, &g_cfg.hostageMap[P_NORTH], 0, 0, 0, 0, "Hostage", "Y", nullptr, P_NORTH },   // console: Knock out
    { 1, "Score", EK_HEADER, nullptr, 0, 0, 0, 0, nullptr, nullptr, nullptr },
    { 1, "Interrogation kill score", EK_INT, &g_interKillScore, 0, 3, 1, 0, "Gameplay", "InterrogationKillScore", "Killing during an interrogation: Unchanged (game / other mods decide), Penalty (original), No penalty, or Bonus (same points as a gain)" },
    { 1, "Weapon upgrades (next level / new weapon)", EK_HEADER, nullptr, 0, 0, 0, 0, nullptr, nullptr, nullptr },
    { 1, "Scope",                 EK_TOGGLE, &g_modAllow[0], 0, 1, 1, 0, "Weapons", "AttachScope", "Off = the bought scope upgrade is not attached (M16, P90, .357). Applies when a weapon is given" },
    { 1, "Silencer",              EK_TOGGLE, &g_modAllow[1], 0, 1, 1, 0, "Weapons", "AttachSilencer", "Off = no silencer on the Colt 1911 / Mac 10 / P90 even when bought" },
    { 1, "Grenade launcher",      EK_TOGGLE, &g_modAllow[2], 0, 1, 1, 0, "Weapons", "AttachGrenadeLauncher", "Off = the M16 stays a plain M16 even when the launcher upgrade is bought" },
    { 1, "Extended magazine",     EK_TOGGLE, &g_modAllow[3], 0, 1, 1, 0, "Weapons", "AttachExtendedMagazine", "Off = normal magazines on the AK103 / OA-93 / USAS12 / MP5" },
    { 1, "Sound", EK_HEADER, nullptr, 0, 0, 0, 0, nullptr, nullptr, nullptr },
    { 1, "Show song titles",      EK_TOGGLE, &g_devSongNames, 0, 1, 1, 0, "Developer", "SongNames", "'Current song: ...' message when the music changes (console display_music_name)" },
    { 1, "Photo mode: L3 + R3 in game (X saves the camera to the log)", EK_HEADER, nullptr, 0, 0, 0, 0, nullptr, nullptr, nullptr },
    { 1, "Photo move speed",      EK_FLOAT, &g_photoMoveSpeed, 0.2f, 6.0f, 0.2f, 1, "Photo", "MoveSpeed", "Free camera move speed in metres a second (LB = slow, RB = fast)" },
    { 1, "Photo turn speed",      EK_FLOAT, &g_photoTurnSpeed, 0.2f, 3.0f, 0.1f, 1, "Photo", "TurnSpeed", "Free camera look speed (LB = fine)" },
    { 1, "Photo invert up/down",  EK_TOGGLE, &g_photoInvertY, 0, 1, 1, 0, "Photo", "InvertY", "On = right stick up looks down" },
    { 1, "Photo true freeze",     EK_TOGGLE, &g_photoTrueFreeze, 0, 1, 1, 0, "Photo", "Freeze", "On = the game stops dead (D-pad right = one frame, hold = play). Off = the old slow motion" },
    { 1, "Photo pauses sounds",   EK_TOGGLE, &g_photoPauseSounds, 0, 1, 1, 0, "Photo", "PauseSounds", "On = sound effects and voices pause while photo mode has the game frozen, like the pause screen" },
    { 1, "Developer", EK_HEADER, nullptr, 0, 0, 0, 0, nullptr, nullptr, nullptr },
    { 1, "Developer mode",        EK_TOGGLE, &g_devMode, 0, 1, 1, 0, "Enhancements", "DeveloperMode", "On = the Cheats & Debug tab (console cheats, position save / load, logging) is shown" },
    { 2, "Presets", EK_HEADER, nullptr, 0, 0, 0, 0, nullptr, nullptr, nullptr },
#ifdef EC_RELEASE
    { 2, "Preset: Original gore",  EK_ACTION, (void*)GorePresetOriginal, 0, 0, 0, 0, nullptr, nullptr, "Sets every row below to the game's own behaviour" },
    { 2, "Preset: Recommended",    EK_ACTION, (void*)GorePresetRecommended, 0, 0, 0, 0, nullptr, nullptr, "Extended Cut defaults: more blood, head wounds, critical hits 25 %" },
    { 2, "Preset: Maximum gore",   EK_ACTION, (void*)GorePresetMaximum, 0, 0, 0, 0, nullptr, nullptr, "Everything at its bloodiest" },
#else
    { 2, "Preset: Original (Retail)", EK_ACTION, (void*)GorePresetOriginal, 0, 0, 0, 0, nullptr, nullptr, "The game as shipped, with all its censorship: black & white interrogation kills, kill penalty, the game's own blood and gore. Sets rows on the Gameplay, HUD & Display, Restored content and Gore tabs; game tables after a restart" },
    { 2, "Preset: Uncut",          EK_ACTION, (void*)GorePresetRecommended, 0, 0, 0, 0, nullptr, nullptr, "What the Gore Patch and the other Punisher plugins uncensored, before the Extended Cut: no black & white on kills, no kill penalty, exploding heads. Game tables after a restart" },
    { 2, "Preset: Extended Cut",   EK_ACTION, (void*)GorePresetMaximum, 0, 0, 0, 0, nullptr, nullptr, "Uncut + everything the Extended Cut adds to blood, gore and gameplay - as brutal as it gets. Game tables after a restart" },
    { 2, "Active preset",          EK_INT, &g_presetShown, 0, 0, 0, 0, nullptr, nullptr, "Which preset all the rows match now. Custom = you changed rows after picking one (that is fine)" },
    { 2, "Game tables (restart)",  EK_INT, &g_tablesSel, 0, 2, 1, 0, "Gore", "Tables", "Which game tables load at the next start (the presets set this too): Original (Retail), Uncut or Extended Cut. The Retail / Uncut tables are made by the installer from your files" },
#endif
    { 2, "Heads", EK_HEADER, nullptr, 0, 0, 0, 0, nullptr, nullptr, nullptr },
    { 2, "Exploding heads",       EK_INT, &g_goreHeads, 0, 2, 1, 0, "Gore", "ExplodingHeads", "Gun quick kills. No gib = entry + exit wound. Slaughter kills always gib" },
    { 2, "Gib stumps",            EK_INT, &g_goreStumps, 0, 2, 1, 0, "Gore", "Stumps", "Original = the game's flat cones. Restored = the developers' torn stumps with bone (they ship turned inward). Random = restored + bloodier + slim / cone legs + tucked arms, a different one each gib" },
    { 2, "Wound variation",       EK_TOGGLE, &g_goreVary, 0, 1, 1, 0, "Gore", "WoundVariation", "On = head wounds shift a little each kill. Off = fixed spots" },
    { 2, "Gunfire head gibs",     EK_INT, &g_goreGunHeads, 0, 3, 1, 0, "Gore", "GunfireHeads", "Normal (game: only some guns), Random 50-50, Off, or Critical hits = a head-shot kill with ANY gun can explode the head" },
    { 2, "Critical hit chance %", EK_INT, &g_goreCritPct, 5, 100, 5, 0, "Gore", "CritChance", "With Critical hits: the chance that a head-shot kill explodes the head" },
    { 2, "Head gib chunks",       EK_INT, &g_headChunks, 0, 4, 1, 0, "Gore", "HeadGibChunks", "Extra chunks thrown with every head gib, like the 2004 Flashback video. 0 = off. From the next gib" },   // v1.63
    { 2, "Blood", EK_HEADER, nullptr, 0, 0, 0, 0, nullptr, nullptr, nullptr },
    { 2, "Special Interrogations & Kills", EK_TOGGLE, &g_envKillBlood, 0, 1, 1, 0, "Gore", "EnvKillBlood", "One switch for ALL the blood and gore the Extended Cut adds to the special (environmental) interrogations and quick kills. On (Extended) = our changes (so far: meat hook marks, spray, drip and pool; semi trailer kick and press blood; casket, propeller and fridge blood). Off (Original) = the game's own blood. From the next kill" },
    { 2, "Gunfire blood on walls", EK_TOGGLE, &g_gunWall, 0, 1, 1, 0, "Gore", "GunfireWallBlood", "On (Extended) = a shot that hits an enemy sprays blood on the wall, floor or object behind him along the bullet, with a few drops below. Off (Original) = the game's own (on PC only bullet holes and drops). Works right away" },   // v1.118
    { 2, "Gun interrogation pool", EK_TOGGLE, &g_gunPool, 0, 1, 1, 0, "Gore", "GunInterrogationPool", "A dark blood pool spreads under the head after a gun-to-head interrogation kill, like the 2004 Flashback video. From the next kill" },   // v1.63
    { 2, "Head pop splatter",     EK_TOGGLE, &g_headSplatter, 0, 1, 1, 0, "Gore", "HeadPopSplatter", "On = most of a head pop's blood drops fall at once around where the head popped, a little on the neck. Off = the game's own drops, which follow the body down and pile up at the neck. From the next gib" },   // v1.66
#ifndef EC_RELEASE   // release 0.4.0: not in this release
    { 2, "Death variety",         EK_TOGGLE, &g_deathVariety, 0, 1, 1, 0, "Gore", "DeathVariety", "Each body falls its own way: the game's death, the death animation only, a ragdoll at once, or the animation then a ragdoll at a random moment. A dying body that touches a wall goes limp right away (no sliding through it). Special interrogations, environment kills and hostages keep theirs" },   // v1.76
#endif
    { 2, "Stump keeps bleeding",  EK_TOGGLE, &g_stumpBleed, 0, 1, 1, 0, "Gore", "StumpBleed", "After a head pop, once the body has come to rest a few blood drops fall from the neck and splat on the floor. From the next gib" },   // v1.70
    { 2, "Gib pieces bleed",      EK_TOGGLE, &g_pieceBlood, 0, 1, 1, 0, "Gore", "GibPieceBlood", "Flying gib pieces and chunks drip blood on the ground and leave a splat where they land. From the next gib" },   // v1.66
    { 2, "Blood on clothes",      EK_TOGGLE, &g_goreClothes, 0, 1, 1, 0, "Gore", "BloodOnClothes", "After a head gib: blood on the chest, a shoulder and the upper back" },
    { 2, "Quick-kill wounds",     EK_TOGGLE, &g_goreKillWounds, 0, 1, 1, 0, "Gore", "KillWounds", "Knife / bash quick kills: 2+ blood marks at the right spots" },
    { 2, "Quick-kill blood layers", EK_INT, &g_decalLayers, 1, 4, 1, 0, "Settings", "DecalLayers", "1 = normal, 2-4 = bloodier (needs the 4 MB decal exe)" },
    { 2, "Floor / wall blood",    EK_INT, &g_goreWorld, 0, 2, 1, 0, "Gore", "WorldBlood", "How much blood stays on floors and walls. Next level load" },
    { 2, "Bullet hit blood",      EK_INT, &g_goreBullet, 0, 3, 1, 0, "Gore", "BulletHitBlood", "Mark at each bullet hit: Normal, Normal + splat, Bigger 2.5x, Heavy 3x + splat" },
    { 3, "HUD", EK_HEADER, nullptr, 0, 0, 0, 0, nullptr, nullptr, nullptr },
    { 3, "HUD size",              EK_INT, &g_hudScaleIdx, 0, 8, 1, 0, "Display", "HudSize", "Auto = same HUD share of the screen in handheld and on a TV. Works right away" },
    { 3, "HUD off",               EK_TOGGLE, &g_devHudOff, 0, 1, 1, 0, "Developer", "HudOff", "Hide the whole HUD - for screenshots (console hud_off)" },
    { 3, "HUD on / off button",   EK_INT, &g_devHudKey, 0, 4, 1, 0, "Developer", "HudToggle", "Hold LB + this D-pad direction to hide / show the HUD. Or any keyboard key: ExtendedCut.ini [Developer] HudToggleKey=F8" },
    { 3, "Reticle only when aiming", EK_TOGGLE, &g_devOldReticle, 0, 1, 1, 0, "Developer", "OldReticle", "The reticle shows only while you zoom-aim (console Old_style_reticle - same picture, no other style)" },
    { 3, "Screen", EK_HEADER, nullptr, 0, 0, 0, 0, nullptr, nullptr, nullptr },
    { 3, "Black & white kill effects", EK_INT, &g_bwFilter, 0, 2, 1, 0, "Display", "BlackWhite", "Black & white screen when an environment interrogation kills. On / Off = this setting wins over other mods (ermaccer's PunisherPlugin has its own switch). Game / other mods = let them decide. Works right away" },
    { 3, "Black & white Slaughter mode", EK_INT, &g_bwSlaughter, 0, 2, 1, 0, "Display", "BlackWhiteSlaughter", "Black & white screen in Slaughter mode. On / Off = this setting wins over other mods. Game / other mods = let them decide. Works right away" },
    { 3, "Windowed (restart)",    EK_TOGGLE, &g_windowed, 0, 1, 1, 0, "Display", "Windowed", "Run in a window instead of full screen (the PC demo 1.00 had it). Not for the Steam Deck. Used the next time the game starts" },
    { 3, "Resolution (restart)",  EK_INT, &g_resIdx, 0, 10, 1, 0, "Display", "Resolution", "Saved to the Widescreen Fix ini. Used the next time the game starts" },
    { 3, "Performance", EK_HEADER, nullptr, 0, 0, 0, 0, nullptr, nullptr, nullptr },   // v1.168
    { 3, "Frame cap",             EK_INT, &g_frameCap, 0, 4, 1, 0, "Display", "FrameCap", "Highest frame rate. Off = the game's own (up to 120). Lower = less heat, fan noise and battery; 50 / 40 / 30 also give steadier frames when 60 is not held. On the Deck in Gaming Mode you can use Steam's limit instead. Works right away" },
    { 3, "Shadow distance (m)",   EK_INT, &g_shadowDist, 5, 40, 1, 0, "Display", "ShadowDistance", "How far from the camera Frank and others get a real shadow (further = the faint round one). Game = 5. Raise it for a wide FOV or a far camera. Works right away" },
    { 3, "Bodies kept",           EK_INT, &g_bodiesKept, 0, 3, 1, 0, "Gore", "BodiesKept", "How many dead bodies stay on screen. Game = the oldest fades once more than 10 are drawn. More bodies = more to draw in big fights. All = they stay for the whole level. Works right away" },   // v1.168
    { 3, "Level memory MB (restart)", EK_INT, &g_levelPoolMB, 0, 256, 32, 0, "Settings", "LevelPoolMB", "0 = the game's 32.5 MB per level. More = room for smooth blacks / HD textures (a level that does not fit hangs on loading). Default 128. Used the next time the game starts" },
    { 4, "Restart the game after a change", EK_HEADER, nullptr, 0, 0, 0, 0, nullptr, nullptr, nullptr },
    { 4, "2004 dives (dive to slide)", EK_TOGGLE, &g_betaDives, 0, 1, 1, 0, "Beta", "Dives", "On = PS2-demo dives for all weapons. Off = final dives (roll). Restart the game to apply" },
    { 4, "Rifle door kick",       EK_TOGGLE, &g_betaKick, 0, 1, 1, 0, "Beta", "RifleDoorKick", "On = cut kick while holding a rifle (PS2 demo). Restart the game to apply" },
    { 4, "Works right away", EK_HEADER, nullptr, 0, 0, 0, 0, nullptr, nullptr, nullptr },
    { 4, "Beta interrogation",    EK_TOGGLE, &g_betaInterrog, 0, 1, 1, 0, "Beta", "Interrogation2004", "2004 style (press shots): no meter. Hurt him enough to break him, without killing him - keep him badly hurt for 3 s. Threat interrogations (gun tension, wood chipper, railings) keep the game's fear rule, just without the meter. Works right away" },   // v1.69
#ifndef EC_RELEASE   // release 0.4.0: not in this release
    { 4, "2004 pistol Slaughter", EK_TOGGLE, &g_psBeta, 0, 1, 1, 0, "Beta", "PistolSlaughter2004", "TEST. The cut 2004 Slaughter Mode rebuilt: with DUAL PISTOLS out, the Slaughter button starts it instead of the knives. Each gun locks its own enemy (red reticles), Frank turns and aims both arms, slow motion, no ammo used, the meter runs down. Other weapons keep the knife mode" },   // v1.82
#endif
    { 4, "2004 crosshair",        EK_TOGGLE, &g_reticle2004, 0, 1, 1, 0, "Beta", "Reticle2004", "The early crosshair from the 2004 footage (the cut pistol Slaughter Mode reticle, still in the game files) instead of the circle, for every gun. Works right away" },   // v1.77
    { 4, "Always play flashbacks", EK_TOGGLE, &g_alwaysFlashbacks, 0, 1, 1, 0, "Beta", "AlwaysFlashbacks", "Flashbacks you already unlocked play again (during an interrogation of a thug from that flashback's gang, once per level, like the first time). Your Extras gallery is not changed" },
    { 4, "Early dev HUD: health + slaughter", EK_TOGGLE, &g_hud2004, 0, 1, 1, 0, "Beta", "Hud2004", "Josh Nizzi dev grabs: the dev skull, faint-framed dingy blue health + solid grey bar (slaughter fills red). Needs the early development HUD mini.vpp. Works right away" },
    { 4, "Early dev HUD: weapons", EK_TOGGLE, &g_hud2004Wep, 0, 1, 1, 0, "Beta", "Hud2004Weapons", "Dev brackets, the dev M16, every weapon in the dev surface, 7-segment clip + reserve numbers, no small holstered picture. Needs the early development HUD mini.vpp. Works right away" },
    { 4, "Controller pause screen", EK_INT, &g_betaPausePic, 0, 2, 1, 0, "Beta", "PauseControllerPicture", "The pause screen (Start) becomes the console controller picture: Xbox (in the PC files, unused) or PS2 (needs the PS2 misc.vpp). Works right away" },
    { 4, "Digital ammo counter",  EK_TOGGLE, &g_betaDigitalAmmo, 0, 1, 1, 0, "Beta", "DigitalAmmo", "On = ammo counter in the unused 7-segment font (beta HUD). Works right away" },
    { 4, "2004 score display",    EK_INT, &g_betaComboHud, 0, 2, 1, 0, "Beta", "ComboHud", "TOTAL / COMBO / BODY COUNT instead of the skull score. Misaligned = like the 2004 shots, Aligned = tidy" },
    { 4, "  Smoke behind it", EK_TOGGLE, &g_betaComboSplash, 0, 1, 1, 0, "Beta", "ComboHudSplash", "Faint grey smoke behind the 2004 score - the same backing the weapon / ammo counter has" },
    { 4, "2004 M16 launcher icon", EK_TOGGLE, &g_hudM16GL, 0, 1, 1, 0, "Beta", "M16LauncherIcon", "HUD icon and ammo pickup card show the M16 with the M203 (2004 beta HUD) when the launcher is attached. Needs the HUD icons mini.vpp. Works right away" },
    { 4, "2004 hostage icon (target)", EK_TOGGLE, &g_betaTargetIcon, 0, 1, 1, 0, "Beta", "TargetHostageIcon", "Human-shield HUD icon becomes the 2004 target cutout. Needs the HUD icons mini.vpp. Works right away" },
    { 4, "2004 enemy health bar", EK_TOGGLE, &g_betaLifebar, 0, 1, 1, 0, "Beta", "Lifebar2004", "Enemy health bar in the striped 2004 style, standing upright beside the enemy. Needs the HUD icons mini.vpp. Works right away" },
    { 4, "Gun tension camera",    EK_INT,   &g_gunCam, 0, 3, 1, 0, "Settings", "GunInterrogationCamera", "Retail / over-the-shoulder + front / Beta (the PS2-demo original) + front / Beta only. From the next gun interrogation" },   // v1.08: moved from Gameplay (user)
    { 4, "Custom interrogation cameras", EK_TOGGLE, &g_envCams, 0, 1, 1, 0, "Settings", "CustomInterrogationCameras", "On = Extended Cut's own angle for the prison noose, plus any you saved yourself (ExtendedCut_cameras.ini, yours win). Save one: photo mode during the interrogation, X. Hold Back 1 s = remove. Off = the game's cameras (Retail)" },   // v1.127
    { 6, "Punisher's costume", EK_HEADER, nullptr, 0, 0, 0, 0, nullptr, nullptr, nullptr },
    { 6, "Outfit",                EK_INT, &g_outfit, 0, 2, 1, 0, "Costume", "Outfit", "Level's own = what each level gives him. Trench coat / T-shirt = that outfit in every level (cutscenes keep the level's own). From the next level or checkpoint load" },
    { 6, "Coat length",           EK_INT, &g_coatLen, 0, 4, 1, 0, "Costume", "CoatLength", "For every kit that has no coat length of its own (Mix parts -> Coat length sets one per kit). Retail = the long trench coat. Jacket = the coat cut short (a leather jacket). 2004 Beta = the longer coat from the 2004 footage (near the ankles). Changes at once" },   // v1.155 / v1.156: live
    { 6, "Prison & jungle levels", EK_INT, &g_pjOwn, 0, 1, 1, 0, "Costume", "PrisonJungleOwn", "Keep their own = in the prison and jungle levels he wears the game's prison / jungle outfit (no outfit or costume change there). Use my outfit = the Outfit and Costume above apply there too. From the next level or checkpoint load" },
    { 6, "Costume",               EK_INT, &g_costumeSel, 0, 0, 1, 0, nullptr, nullptr, "Every kit in your Costume Library (Group / Name). Left / right = next kit - he changes RIGHT AWAY. The first use of a picture converts it once (about a second), then it loads from the cache. Level files = what the level files carry" },
    { 6, "In-game skulls",        EK_INT, &g_costumeSkulls, 0, 1, 1, 0, "Costume", "Skulls", "Follow costume = the skulls on the HUD, over enemies, at hotspots and in the menus change with the picked costume (when its folder has skulls; Costume Launcher 0.9.26+). Keep Apply's = the skulls the launcher's Apply wrote. Changes at once" },
    { 6, "Health bar skull",      EK_INT, &g_costumeHudSkull, 0, 1, 1, 0, "Costume", "HudSkull", "Follow costume = the small skull on the health bar (and next to the score - the game uses one picture for both) changes with the costume, like the other skulls. Retail = it always stays the game's own. Changes at once" },   // v1.139
    { 6, "Reload costume files",  EK_ACTION, (void*)CostumeReloadAction, 0, 0, 0, 0, nullptr, nullptr, "Reads your Costume Library again (kits, parts, skulls you added or changed in the launcher) and shows the picked kit at once" },
    { 6, "Mix parts", EK_HEADER, nullptr, 0, 0, 0, 0, nullptr, nullptr, nullptr },   // v1.58: changes on top of the picked kit
    { 6, "Skull",                 EK_INT, &g_mixSkull, 0, 0, 1, 0, nullptr, nullptr, "The skull printed on the skull shirt. Also the skulls on the HUD" },
    { 6, "Shirt background",      EK_INT, &g_mixShirt, 0, 0, 1, 0, nullptr, nullptr, "The shirt colour under the skull" },
    { 6, g_mixLabel[0],  EK_INT, &g_mixSel[0],  0, 0, 1, 0, nullptr, nullptr, "Left / right: other styles.  * = changed.  X = back to the kit's" },
    { 6, g_mixLabel[1],  EK_INT, &g_mixSel[1],  0, 0, 1, 0, nullptr, nullptr, "Left / right: other styles.  * = changed.  X = back to the kit's" },
    { 6, g_mixLabel[2],  EK_INT, &g_mixSel[2],  0, 0, 1, 0, nullptr, nullptr, "Left / right: other styles.  * = changed.  X = back to the kit's" },
    { 6, g_mixLabel[3],  EK_INT, &g_mixSel[3],  0, 0, 1, 0, nullptr, nullptr, "Left / right: other styles.  * = changed.  X = back to the kit's" },
    { 6, g_mixLabel[4],  EK_INT, &g_mixSel[4],  0, 0, 1, 0, nullptr, nullptr, "Left / right: other styles.  * = changed.  X = back to the kit's" },
    { 6, g_mixLabel[5],  EK_INT, &g_mixSel[5],  0, 0, 1, 0, nullptr, nullptr, "Left / right: other styles.  * = changed.  X = back to the kit's" },
    { 6, g_mixLabel[6],  EK_INT, &g_mixSel[6],  0, 0, 1, 0, nullptr, nullptr, "Left / right: other styles.  * = changed.  X = back to the kit's" },
    { 6, g_mixLabel[7],  EK_INT, &g_mixSel[7],  0, 0, 1, 0, nullptr, nullptr, "Left / right: other styles.  * = changed.  X = back to the kit's" },
    { 6, g_mixLabel[8],  EK_INT, &g_mixSel[8],  0, 0, 1, 0, nullptr, nullptr, "Left / right: other styles.  * = changed.  X = back to the kit's" },
    { 6, g_mixLabel[9],  EK_INT, &g_mixSel[9],  0, 0, 1, 0, nullptr, nullptr, "Left / right: other styles.  * = changed.  X = back to the kit's" },
    { 6, g_mixLabel[10], EK_INT, &g_mixSel[10], 0, 0, 1, 0, nullptr, nullptr, "Left / right: other styles.  * = changed.  X = back to the kit's" },
    { 6, g_mixLabel[11], EK_INT, &g_mixSel[11], 0, 0, 1, 0, nullptr, nullptr, "Left / right: other styles.  * = changed.  X = back to the kit's" },
    { 6, g_mixLabel[12], EK_INT, &g_mixSel[12], 0, 0, 1, 0, nullptr, nullptr, "Left / right: other styles.  * = changed.  X = back to the kit's" },
    { 6, g_mixLabel[13], EK_INT, &g_mixSel[13], 0, 0, 1, 0, nullptr, nullptr, "Left / right: other styles.  * = changed.  X = back to the kit's" },
    { 6, g_mixLabel[14], EK_INT, &g_mixSel[14], 0, 0, 1, 0, nullptr, nullptr, "Left / right: other styles.  * = changed.  X = back to the kit's" },
    { 6, g_mixLabel[15], EK_INT, &g_mixSel[15], 0, 0, 1, 0, nullptr, nullptr, "Left / right: other styles.  * = changed.  X = back to the kit's" },
    { 6, "  Coat length",         EK_INT, &g_mixCoat, 0, 5, 1, 0, nullptr, nullptr, "This kit's coat length. Saved into the kit with Save over this kit / Save as new kit. Unchanged = the kit's own, or the Coat length above when the kit has none.  * = changed.  X = back to the kit's" },   // v1.157
    { 6, g_mixMoreLabel,        EK_ACTION, (void*)MixMoreAction, 0, 0, 0, 0, nullptr, nullptr, "Teeth, hair, strap and holsters" },   // v1.59
    { 6, "Save as new kit",       EK_ACTION, (void*)LibSaveKitAction, 0, 0, 0, 0, nullptr, nullptr, "Saves this kit with your changes as a new kit (Made in game)" },
    { 6, "Save over this kit",    EK_ACTION, (void*)LibOverwriteKitAction, 0, 0, 0, 0, nullptr, nullptr, "Writes your Mix parts changes into this kit itself (press twice). Keeps one backup of the old version (.bak, replaced each time)" },   // v1.71
    { 6, "Rename kit",            EK_ACTION, (void*)LibRenameKitAction, 0, 0, 0, 0, nullptr, nullptr, "Type a new name for this kit" },   // v1.62
    { 6, "Weapon Skin", EK_HEADER, nullptr, 0, 0, 0, 0, nullptr, nullptr, nullptr },   // v1.46 (user): from Gameplay
    { 6, "Colt .45",              EK_INT, &g_blackColt, 0, 1, 1, 0, "Weapons", "BlackColt", "The Punisher's own Colt .45s (one or two, HUD and pickup picture too); enemies keep the game's Colt. Original = the game's silver Colt. 04 Movie = black with silver details and the gold medallion. Works right away" },
    { 7, "Achievements",          EK_TOGGLE, &g_achOn, 0, 1, 1, 0, "Achievements", "Enabled", "On = unlock achievements while you play (pop-up + this page). Your game save is not changed" },
    { 7, g_achRowLabel[0],        EK_ACTION, (void*)AchRowTotal, 0, 0, 0, 0, nullptr, nullptr, g_achRowHelp[0] },
    { 7, g_achRowLabel[1], EK_ACTION, (void*)AchRowAct<0>, 0, 0, 0, 0, nullptr, nullptr, g_achRowHelp[1] },
    { 7, g_achRowLabel[2], EK_ACTION, (void*)AchRowAct<1>, 0, 0, 0, 0, nullptr, nullptr, g_achRowHelp[2] },
    { 7, g_achRowLabel[3], EK_ACTION, (void*)AchRowAct<2>, 0, 0, 0, 0, nullptr, nullptr, g_achRowHelp[3] },
    { 7, g_achRowLabel[4], EK_ACTION, (void*)AchRowAct<3>, 0, 0, 0, 0, nullptr, nullptr, g_achRowHelp[4] },
    { 7, g_achRowLabel[5], EK_ACTION, (void*)AchRowAct<4>, 0, 0, 0, 0, nullptr, nullptr, g_achRowHelp[5] },
    { 7, g_achRowLabel[6], EK_ACTION, (void*)AchRowAct<5>, 0, 0, 0, 0, nullptr, nullptr, g_achRowHelp[6] },
    { 7, g_achRowLabel[7], EK_ACTION, (void*)AchRowAct<6>, 0, 0, 0, 0, nullptr, nullptr, g_achRowHelp[7] },
    { 7, g_achRowLabel[8], EK_ACTION, (void*)AchRowAct<7>, 0, 0, 0, 0, nullptr, nullptr, g_achRowHelp[8] },
    { 7, g_achRowLabel[9], EK_ACTION, (void*)AchRowAct<8>, 0, 0, 0, 0, nullptr, nullptr, g_achRowHelp[9] },
    { 7, g_achRowLabel[10], EK_ACTION, (void*)AchRowAct<9>, 0, 0, 0, 0, nullptr, nullptr, g_achRowHelp[10] },
    { 7, g_achRowLabel[11], EK_ACTION, (void*)AchRowAct<10>, 0, 0, 0, 0, nullptr, nullptr, g_achRowHelp[11] },
    { 7, g_achRowLabel[12], EK_ACTION, (void*)AchRowAct<11>, 0, 0, 0, 0, nullptr, nullptr, g_achRowHelp[12] },
    { 7, g_achRowLabel[13], EK_ACTION, (void*)AchRowAct<12>, 0, 0, 0, 0, nullptr, nullptr, g_achRowHelp[13] },
    { 7, g_achRowLabel[14], EK_ACTION, (void*)AchRowAct<13>, 0, 0, 0, 0, nullptr, nullptr, g_achRowHelp[14] },
    { 7, g_achRowLabel[15], EK_ACTION, (void*)AchRowAct<14>, 0, 0, 0, 0, nullptr, nullptr, g_achRowHelp[15] },
    { 7, g_achRowLabel[16], EK_ACTION, (void*)AchRowAct<15>, 0, 0, 0, 0, nullptr, nullptr, g_achRowHelp[16] },
    { 7, g_achRowLabel[17], EK_ACTION, (void*)AchRowAct<-1>, 0, 0, 0, 0, nullptr, nullptr, g_achRowHelp[17] },
    { 5, "Cheats (developer console switches)", EK_HEADER, nullptr, 0, 0, 0, 0, nullptr, nullptr, nullptr },
    { 5, "Invulnerable",          EK_TOGGLE, &g_devInvuln, 0, 1, 1, 0, "Developer", "Invulnerable", "The Punisher takes no damage (console invulnerable)" },
    { 5, "Slaughter meter full",  EK_TOGGLE, &g_devSlaughter, 0, 1, 1, 0, "Developer", "SlaughterCheat", "Slaughter Mode meter always full (console slaughter_cheat)" },
    { 5, "Unlimited env. kills",  EK_TOGGLE, &g_devUnlimitedEnv, 0, 1, 1, 0, "Developer", "UnlimitedEnvActions", "Environment interrogations AND environment quick kills (fryer, stove, fuse box ...) can be used again" },
    { 5, "No enemy respawn",      EK_TOGGLE, &g_devNoRespawn, 0, 1, 1, 0, "Developer", "NoRespawn", "Enemy spawners stop making new enemies (console no_respawn)" },
    { 5, "No ragdolls",           EK_TOGGLE, &g_devNoRagdoll, 0, 1, 1, 0, "Developer", "NoRagdolls", "Bodies only play their death animations, no physics (the Xbox developer console's Use_ragdoll switch). For comparing. From the next death" },   // v1.70
    { 5, "Big head mode",         EK_TOGGLE, &g_devBigHead, 0, 1, 1, 0, "Developer", "BigHead", "Everyone's head x2.5 (console Big_head_mode). Works right away" },
    { 5, "Slow motion",           EK_FLOAT, &g_devSlowmo, 1.0f, 4.0f, 0.25f, 2, "Developer", "Slowmo", "1.00 = normal speed, bigger = slower (console slowmo). Quick kills reset it" },
    { 5, "Testing", EK_HEADER, nullptr, 0, 0, 0, 0, nullptr, nullptr, nullptr },
    { 5, "Save position",         EK_ACTION, (void*)SavePosition, 0, 0, 0, 0, nullptr, nullptr, "Remembers where you stand (kept after a restart). For testing a spot again without walking there" },
    { 5, "Load position",         EK_ACTION, (void*)LoadPosition, 0, 0, 0, 0, nullptr, nullptr, "Moves you to the saved spot. SAME LEVEL ONLY. Not a checkpoint: killed enemies stay dead (restart the section for fresh ones)" },
    { 5, "Log my position",       EK_ACTION, (void*)LogPlayerPosition, 0, 0, 0, 0, nullptr, nullptr, "Writes where you stand (x y z, facing) to ExtendedCut.log - for placing new hotspots" },
#ifndef EC_RELEASE
    { 5, "Achievements tab",      EK_TOGGLE, &g_achTabShow, 0, 1, 1, 0, "Achievements", "ShowTab", "Temporary (test builds): Off hides the Achievements tab. Works right away" },
#endif
    { 5, "Log bones (animation tests)", EK_TOGGLE, &g_devLogBones, 0, 1, 1, 0, "Developer", "LogBones", "Writes every bone of both actors to the log 1-7 s into each interrogation (+ player dumps on L3 + R3). Off for normal play" },
};
static const int kEnhCount = (int)(sizeof(kEnh) / sizeof(kEnh[0]));
static int   g_enhPage = 0, g_enhSel = 0;     // v0.56: g_enhSel = position in the VISIBLE rows of the page
// ---- v0.56: folding sections, visible rows, remembered place, rows that need a missing file
static bool  g_secOpen[kEnhCount];
static bool  g_enhStateLoaded = false;
// v1.38: the tabs shown = a list (Cheats & Debug sits in the middle now). Page 5 Cheats & Debug only with Developer
// mode; page 7 Achievements not in the public release (they come later) -> there Costume is the last tab.
static bool  EnhPageShown(int p)
{
    if (p < 0 || p >= kEnhPageCount) return false;
    if (p == 5) return g_devMode != 0;
    if (p == 7 && !g_achTabShow) return false;   // v1.46
#ifdef EC_RELEASE
    if (p == 7) return false;
#endif
    return true;
}
static int   EnhPagesVisible() { int n = 0; for (int p = 0; p < kEnhPageCount; ++p) if (EnhPageShown(p)) ++n; return n; }
static int   EnhPageAt(int i) { for (int p = 0; p < kEnhPageCount; ++p) if (EnhPageShown(p) && i-- == 0) return p; return 0; }
static int   EnhPagePos(int page) { int i = 0; for (int p = 0; p < kEnhPageCount; ++p) if (EnhPageShown(p)) { if (p == page) return i; ++i; } return 0; }
static int   EnhHeaderOf(int i)
{
    for (int j = i; j >= 0 && kEnh[j].page == kEnh[i].page; --j) if (kEnh[j].kind == EK_HEADER) return j;
    return -1;
}
// v1.58: rows that depend on the costume library (Mix parts: only with a library + a picked kit; a part row only when
// that part dresses the outfit he wears now, and only as many rows as the library has part folders)
static bool MixPartCoversFront(int outfit)   // a picked part writes texture 04 for this outfit (2 T-shirt, 3 coat)
{
    for (auto& e : g_libNow) if (e.first == (outfit == 3 ? "punps2_trench04" : "pun_tshirt_04")) return e.second.type == SRC_FILE && e.second.a.find("\\Parts\\") != std::string::npos;
    return false;
}
static bool  MixIsPartRow(const EnhItem& it) { return it.ptr >= (void*)&g_mixSel[0] && it.ptr < (void*)&g_mixSel[kMixMax]; }
static int   MixFrontPart()   // v1.59: the Shirt Front part row (texture 04 only), -1 = none
{
    for (size_t j = 0; j < g_libParts.size() && j < (size_t)kMixMax; ++j)
        if (g_libParts[j].slots.size() == 1 && g_libParts[j].slots[0].second == 4) return (int)j;
    return -1;
}
static bool  EnhRowShown(int i)
{
    const EnhItem& it = kEnh[i];
    bool mixHeader = it.kind == EK_HEADER && !strcmp(it.label, "Mix parts");
    bool mixRow = it.ptr == &g_mixSkull || it.ptr == &g_mixShirt || it.ptr == &g_mixCoat || it.ptr == (void*)LibSaveKitAction || it.ptr == (void*)LibOverwriteKitAction || it.ptr == (void*)LibRenameKitAction || it.ptr == (void*)MixMoreAction || MixIsPartRow(it);
    if (!mixHeader && !mixRow) return true;
    if (!LibOn() || g_costumeSel <= 0) return false;
    if (MixIsPartRow(it)) {                         // v1.59: every part in every level (user: kits are set up for both outfits)
        int j = (int)((int*)it.ptr - g_mixSel);
        if (j >= (int)g_libParts.size()) return false;
        return !g_libParts[j].minor || g_mixMoreOpen;
    }
    if (it.ptr == (void*)MixMoreAction) { for (auto& p : g_libParts) if (p.minor) return true; return false; }
    if (it.ptr == &g_mixSkull || it.ptr == &g_mixShirt)   // v1.59: only while a skull shirt is used (Shirt Front None / no front part)
        return !MixPartCoversFront(2) || !MixPartCoversFront(3);
    return true;
}
static int   EnhVisible(int page, int* out)
{
    int n = 0;
    // v1.59: Mix parts rows in the author's order - Skull + Shirt background right under Shirt Front, "More parts" before the
    // first minor part (they sit elsewhere in kEnh; emitted inline here)
    int front = MixFrontPart(), iSkull = -1, iShirt = -1, iMore = -1, firstMinor = -1, iCoat = -1, coatPart = -1;
    for (size_t j = 0; j < g_libParts.size() && j < (size_t)kMixMax; ++j)   // v1.157: Coat length right under the coat part
        for (auto& s : g_libParts[j].slots) if (s.first == 2 && s.second == 6) { coatPart = (int)j; break; }
    for (int i = 0; i < kEnhCount; ++i) {
        if (kEnh[i].ptr == &g_mixCoat) iCoat = i;
        if (kEnh[i].ptr == &g_mixSkull) iSkull = i; else if (kEnh[i].ptr == &g_mixShirt) iShirt = i;
        else if (kEnh[i].ptr == (void*)MixMoreAction) iMore = i;
    }
    for (size_t j = 0; j < g_libParts.size() && j < (size_t)kMixMax; ++j) if (g_libParts[j].minor) { firstMinor = (int)j; break; }
    auto add = [&](int i) {
        if (!EnhRowShown(i)) return;
        if (kEnh[i].kind == EK_HEADER) { out[n++] = i; return; }
        int h = EnhHeaderOf(i);
        if (h < 0 || g_secOpen[h]) out[n++] = i;
    };
    for (int i = 0; i < kEnhCount; ++i) {
        if (kEnh[i].page != page) continue;
        if (front >= 0 && (i == iSkull || i == iShirt)) continue;
        if (firstMinor >= 0 && i == iMore) continue;
        if (coatPart >= 0 && i == iCoat) continue;
        if (MixIsPartRow(kEnh[i])) {
            int j = (int)((int*)kEnh[i].ptr - g_mixSel);
            if (j == firstMinor && iMore >= 0) add(iMore);
            add(i);
            if (j == front) { if (iSkull >= 0) add(iSkull); if (iShirt >= 0) add(iShirt); }
            if (j == coatPart && iCoat >= 0) add(iCoat);
            continue;
        }
        add(i);
    }
    return n;
}
static int   EnhSectionSize(int h)          // settings under header h
{
    int c = 0;
    for (int i = h + 1; i < kEnhCount && kEnh[i].page == kEnh[h].page && kEnh[i].kind != EK_HEADER; ++i) if (EnhRowShown(i)) ++c;   // v1.58: shown rows only
    return c;
}
static void  EnhStateLoad()
{
    char ini[MAX_PATH]; snprintf(ini, sizeof(ini), "%s\\ExtendedCut.ini", g_dir);
    char buf[128];
    int last = -1;                                  // default: the first section of each tab open, the rest closed
    for (int i = 0; i < kEnhCount; ++i) if (kEnh[i].kind == EK_HEADER) { g_secOpen[i] = kEnh[i].page != last; last = kEnh[i].page; }
    GetPrivateProfileStringA("Enhancements", "MenuSections4", "", buf, sizeof(buf), ini);   // v1.169: MenuSections4 (v1.168 added the Performance header, the old order would shift); v1.46: MenuSections2 (headers moved: Weapon Skin); v1.16: new key (the Costume tab moved headers; the old OpenSections order is ignored once)
    if (buf[0]) {                                   // one 0 / 1 per header, in table order
        int k = 0;
        for (int i = 0; i < kEnhCount; ++i) if (kEnh[i].kind == EK_HEADER) {
            if (buf[k] == '0' || buf[k] == '1') g_secOpen[i] = buf[k] == '1';
            if (buf[k]) ++k;
        }
    }
    g_mixMoreOpen = GetPrivateProfileIntA("Enhancements", "MixMoreParts", 0, ini) ? 1 : 0; MixMoreLabel();   // v1.59
    g_enhPage = GetPrivateProfileIntA("Enhancements", "MenuTab", 0, ini);
    if (!EnhPageShown(g_enhPage)) g_enhPage = 0;
    int item = GetPrivateProfileIntA("Enhancements", "MenuRow", -1, ini);
    g_enhSel = 0;
    if (item >= 0 && item < kEnhCount && kEnh[item].page == g_enhPage) {
        static int vis[kEnhCount];
        int n = EnhVisible(g_enhPage, vis), h = EnhHeaderOf(item);
        for (int k = 0; k < n; ++k) if (vis[k] == h) g_enhSel = k;
        for (int k = 0; k < n; ++k) if (vis[k] == item) g_enhSel = k;
    }
    g_enhStateLoaded = true;
}
static void  EnhStateSave()
{
    char ini[MAX_PATH]; snprintf(ini, sizeof(ini), "%s\\ExtendedCut.ini", g_dir);
    char buf[128]; int k = 0;
    for (int i = 0; i < kEnhCount && k < 120; ++i) if (kEnh[i].kind == EK_HEADER) buf[k++] = g_secOpen[i] ? '1' : '0';
    buf[k] = 0;
    WritePrivateProfileStringA("Enhancements", "MenuSections4", buf, ini);   // v1.169: key 4; v1.58: + Mix parts header
    WritePrivateProfileStringA("Enhancements", "MenuSections3", nullptr, ini);   // v1.169: drop the old key
    char v[16]; snprintf(v, sizeof(v), "%d", g_enhPage);
    WritePrivateProfileStringA("Enhancements", "MenuTab", v, ini);
    WritePrivateProfileStringA("Enhancements", "MixMoreParts", g_mixMoreOpen ? "1" : "0", ini);   // v1.59
    static int vis[kEnhCount];
    int n = EnhVisible(g_enhPage, vis);
    snprintf(v, sizeof(v), "%d", (g_enhSel >= 0 && g_enhSel < n) ? vis[g_enhSel] : -1);
    WritePrivateProfileStringA("Enhancements", "MenuRow", v, ini);
}
static const char* EnhNeeds(const EnhItem& it)    // a row whose file is missing: what it needs (else nullptr)
{
    static DWORD at = 0; static bool h04 = true, life = true, gl = true, tgt = true;
    if (!at || GetTickCount() - at > 2000) {        // texture lookups at most every 2 s
        at = GetTickCount() | 1;
        h04 = H04Find("hud2004_skull.tga") >= 0; life = H04Find("hs_lifebar_2004.tga") >= 0;
        gl = H04Find("ws_m16_gl.tga") >= 0;       tgt = H04Find("ws_target_cutout.tga") >= 0;
    }
    if ((it.ptr == &g_hud2004 || it.ptr == &g_hud2004Wep) && !h04) return "Needs the early development HUD mini.vpp - not installed";
    if (it.ptr == &g_outfit && g_outfitMissing && g_outfit != 0)   // v1.167 (Reddit: installer closed before "outfits")
        return "Outfit files not installed - run Install.exe again and choose 1 (Install). Until then: Level's own";
    if (it.ptr == &g_betaLifebar && !life)    return "Needs the HUD icons mini.vpp - not installed";
    if (it.ptr == &g_hudM16GL && !gl)         return "Needs the HUD icons mini.vpp - not installed";
    if (it.ptr == &g_betaTargetIcon && !tgt)  return "Needs the HUD icons mini.vpp - not installed";
    if ((it.ptr == &g_betaDives && g_betaDivesHave == 0) || (it.ptr == &g_betaKick && g_betaKickHave == 0))
        return "Needs the PS2 demo animations (perm_mot.vpp) - not in this build yet";
    return nullptr;
}
static bool  g_enhDirty = false;
static void EnhMarkDirty() { g_enhDirty = true; }
static char  g_enhStatus[96] = "";
static DWORD g_enhStatusAt = 0;
static bool  g_enhBackupDone = false;

static void EnhStatus(const char* s) { strncpy(g_enhStatus, s, sizeof(g_enhStatus) - 1); g_enhStatusAt = GetTickCount(); }
// v0.52: gore presets (Gore page). Values: heads 0 off / 1 random / 2 always; gunfire 0 normal .. 3 critical hits;
// world blood 0 normal / 1 large / 2 huge; bullet 0 normal / 3 normal + splat / 1 bigger / 2 heavy; layers 1-4.
static void GorePreset(int heads, int vary, int gun, int crit, int clothes, int kw, int layers, int world, int bullet, const char* name)
{
    g_goreHeads = heads; g_goreVary = vary; g_goreGunHeads = gun; g_goreCritPct = crit; g_goreClothes = clothes;
    g_goreKillWounds = kw; g_decalLayers = layers; g_goreWorld = world; g_goreBullet = bullet;
    g_enhDirty = true;
    char m[96]; snprintf(m, sizeof(m), "Gore preset: %s", name); EnhStatus(m); Log("menu: %s", m);
}
// v1.40 (user, Nov 21): three whole-game presets instead of the three gore presets. They set rows on every tab
// (Gameplay score, HUD & Display black & white, Restored content gun camera, all Gore rows) and the game tables for the
// next start; every row stays free to change afterwards ("Active preset" then shows Custom).
//   Original (Retail) = the game as shipped: B&W on interrogation kills, kill penalty, retail gun camera, no plugin gore
//   Uncut = what the Gore Patch + the other plugins uncensored (ermaccer: no B&W on kills, no negative points;
//           gore-patched exe: exploding heads), nothing of ours
//   Extended Cut = Uncut + all of ours, as brutal as it gets
struct PresetVals { int score, bw, bwSl, gunCam, stumps, envBlood, heads, vary, gun, crit, clothes, kw, layers, world, bullet, pool, chunks, splat, bleed, stump, death, wall, cams; };
static const PresetVals kPresets[3] = {
    { 1, 1, 1, 0, 0, 0, 0, 0, 0, 25, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },     // Original (Retail) (v1.127: + custom interrogation cameras)
    { 2, 0, 1, 0, 0, 0, 2, 0, 0, 25, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 },     // Uncut
    { 3, 0, 1, 1, 2, 1, 2, 1, 3, 60, 1, 1, 4, 2, 2, 1, 3, 1, 1, 1, 1, 1, 1 },     // Extended Cut (v1.118: + gunfire wall blood) (v1.63: + gun interrogation pool, 3 head gib chunks; v1.66: splatter, bleeding pieces)
};
static int PresetActive()   // 0..2, or -1 = Custom
{
    for (int k = 0; k < 3; ++k) {
        const PresetVals& v = kPresets[k];
        if (g_interKillScore == v.score && g_bwFilter == v.bw && g_bwSlaughter == v.bwSl && g_gunCam == v.gunCam &&
            g_goreStumps == v.stumps && g_envKillBlood == v.envBlood && g_goreHeads == v.heads && g_goreVary == v.vary &&
            g_goreGunHeads == v.gun && (v.gun != 3 || g_goreCritPct == v.crit) && g_goreClothes == v.clothes &&
            g_goreKillWounds == v.kw && g_decalLayers == v.layers && g_goreWorld == v.world && g_goreBullet == v.bullet &&
            g_gunPool == v.pool && g_headChunks == v.chunks && g_headSplatter == v.splat && g_pieceBlood == v.bleed && g_stumpBleed == v.stump && g_deathVariety == v.death && g_gunWall == v.wall && g_envCams == v.cams && g_tablesSel == k) return k;
    }
    return -1;
}
static void PresetApply(int k)
{
    const PresetVals& v = kPresets[k];
    g_interKillScore = v.score; g_bwFilter = v.bw; g_bwSlaughter = v.bwSl; g_gunCam = v.gunCam;
    g_goreStumps = v.stumps; g_envKillBlood = v.envBlood; g_gunPool = v.pool; g_headChunks = v.chunks; g_headSplatter = v.splat; g_pieceBlood = v.bleed; g_stumpBleed = v.stump; g_deathVariety = v.death; g_gunWall = v.wall; g_envCams = v.cams;
    GorePreset(v.heads, v.vary, v.gun, v.crit, v.clothes, v.kw, v.layers, v.world, v.bullet, kTablesNames[k]);
    g_tablesSel = k;
    char m[160];
    if (g_tablesLoaded != k)
        snprintf(m, sizeof(m), "Preset: %s - game tables after a restart%s", kTablesNames[k], TablesFileThere(k) ? "" : " (not installed yet)");
    else snprintf(m, sizeof(m), "Preset: %s", kTablesNames[k]);
    EnhStatus(m); Log("menu: %s", m);
}
#ifdef EC_RELEASE
// v1.42 (user: the whole-game presets wait until the Retail / Uncut tables are done and tested): the public release
// keeps the v0.52 gore presets (Gore rows only) and has no tables switch
static void GorePresetOriginal()    { g_envCams = 0; g_goreStumps = 0; g_envKillBlood = 0; g_gunWall = 0; GorePreset(2, 0, 0, 25, 0, 0, 1, 0, 0, "Original"); }
static void GorePresetRecommended() { g_envCams = 1; g_goreStumps = 1; g_envKillBlood = 1; g_gunWall = 1; GorePreset(1, 1, 3, 25, 1, 1, 2, 1, 3, "Recommended"); }
static void GorePresetMaximum()     { g_envCams = 1; g_goreStumps = 2; g_envKillBlood = 1; g_gunWall = 1; GorePreset(2, 1, 3, 60, 1, 1, 4, 2, 2, "Maximum gore"); }
#else
static void GorePresetOriginal()    { PresetApply(0); }
static void GorePresetRecommended() { PresetApply(1); }
static void GorePresetMaximum()     { PresetApply(2); }
#endif
static int EnhPageItems(int page, int* first)
{
    int n = 0; *first = -1;
    for (int i = 0; i < kEnhCount; ++i) if (kEnh[i].page == page) { if (*first < 0) *first = i; ++n; }
    return n;
}
static void EnhValueText(const EnhItem& it, char* out, size_t n)
{
    if (it.kind == EK_HEADER) { if (n) out[0] = 0; return; }
    switch (it.kind) {
    case EK_FLOAT:  snprintf(out, n, "%.*f", it.dec, *(float*)it.ptr); break;
    case EK_INT:
        if (it.ptr == &g_hudScaleIdx) {   // v0.42
            int v = *(int*)it.ptr;
            if (v == 0) snprintf(out, n, "Auto  (now %d %%)", (int)(HudScaleNow() * 100.0f + 0.5f));
            else snprintf(out, n, "%s", (v > 0 && v < kHudScaleCount) ? kHudScaleNames[v] : "?");
            break;
        }
        if (it.ptr == &g_resIdx) {
            int v = *(int*)it.ptr;
            snprintf(out, n, "%s  (now %dx%d)", (v >= 0 && v < kResCount) ? kRes[v].name : "?",
                     *(volatile int*)0x913250, *(volatile int*)0x913254); break;
        }
        if (it.ptr == &g_betaComboHud) {   // v0.34.4: named values
            static const char* k[3] = { "Off", "Misaligned", "Aligned" };
            int v = *(int*)it.ptr; snprintf(out, n, "%s", (v >= 0 && v <= 2) ? k[v] : "?"); break;
        }
        if (it.ptr == &g_devHudKey) {   // v0.50.5
            static const char* hk[5] = { "Off", "LB + D-pad Up", "LB + D-pad Down", "LB + D-pad Left", "LB + D-pad Right" };
            int x = *(int*)it.ptr; snprintf(out, n, "%s", (x >= 0 && x <= 4) ? hk[x] : "?"); break;
        }
        if (it.ptr == &g_gunCam) {   // v0.54
            int x = *(int*)it.ptr; snprintf(out, n, "%s", (x >= 0 && x <= 3) ? kGunCamNames[x] : "?"); break;
        }
        if (it.ptr == &g_betaPausePic) {   // v0.50.10
            static const char* pp[3] = { "Off", "Xbox", "PS2" };
            int x = *(int*)it.ptr; snprintf(out, n, "%s", (x >= 0 && x <= 2) ? pp[x] : "?"); break;
        }
        if (it.ptr == &g_costumeSel) {   // v1.12
            int x = *(int*)it.ptr;
            if (x <= 0 || x > (int)g_costumeNames.size()) snprintf(out, n, "%s", g_costumeNames.empty() ? "Level files (no costumes yet)" : "Level files");
            else {
                int same = CostumeSameCount(x);                       // v1.23
                if (same) snprintf(out, n, "%s (+%d)", g_costumeNames[x - 1].c_str(), same);
                else snprintf(out, n, "%s", g_costumeNames[x - 1].c_str());
            }
            break;
        }
        if (it.ptr == &g_costumeSkulls) {   // v1.19
            snprintf(out, n, "%s", *(int*)it.ptr ? "Follow costume" : "Keep Apply's"); break;
        }
        if (it.ptr == &g_costumeHudSkull) {   // v1.139
            snprintf(out, n, "%s", *(int*)it.ptr ? "Follow costume" : "Retail"); break;
        }
        if (it.ptr == &g_mixSkull || it.ptr == &g_mixShirt || (it.ptr >= (void*)&g_mixSel[0] && it.ptr < (void*)&g_mixSel[kMixMax])) {   // v1.58
            // v1.59: just the name; " *" = changed from the kit (user: "Kit's (..)" took too much room)
            const LibKit* k = LibKitOf(g_costumeSel); int v = *(int*)it.ptr; std::string kit, now;
            if (it.ptr == &g_mixSkull) {
                kit = k && !k->skull.empty() ? LibStem(k->skull) : "No skull";
                now = v > (int)g_libSkulls.size() ? "No skull" : v > 0 ? LibStem(g_libSkulls[v - 1]) : "";
            } else if (it.ptr == &g_mixShirt) {
                kit = k && !k->shirt.empty() ? LibStem(k->shirt) : !g_libShirts.empty() ? LibStem(g_libShirts[0]) : "Plain";
                now = v > 0 && v <= (int)g_libShirts.size() ? LibStem(g_libShirts[v - 1]) : "";
            } else {
                int j = (int)((int*)it.ptr - g_mixSel);
                if (j < (int)g_libParts.size()) {
                    const LibPart& p = g_libParts[j];
                    const char* none = p.slots.size() == 1 && p.slots[0].second == 4 ? "Skull shirt" : "Game's own";
                    kit = none; if (k) for (auto& kp : k->parts) if (!_stricmp(kp.first.c_str(), p.folder.c_str())) kit = kp.second;
                    now = v > (int)p.styles.size() ? none : v > 0 ? p.styles[v - 1] : "";
                }
            }
            if (v == 0 || now.empty()) snprintf(out, n, "%s", kit.c_str()); else snprintf(out, n, "%s *", now.c_str());
            break;
        }
        if (it.ptr == &g_outfit) {   // v1.10
            static const char* w[3] = { "Level's own", "Trench coat", "T-shirt" };
            int x = *(int*)it.ptr; snprintf(out, n, "%s", (x >= 0 && x <= 2) ? w[x] : "?"); break;
        }
        if (it.ptr == &g_mixCoat) {   // v1.157
            static const char* w[5] = { "Retail", "Jacket", "Jacket", "Jacket", "2004 Beta (long)" };   // v1.163: 1 / 2 read as 3
            const LibKit* k = LibKitOf(g_costumeSel); int v = *(int*)it.ptr;
            if (v > 0 && v <= 5) snprintf(out, n, "%s *", w[v - 1]);
            else if (k && k->coatLen >= 0) snprintf(out, n, "%s", w[k->coatLen]);
            else snprintf(out, n, "Default (%s)", w[g_coatLen >= 0 && g_coatLen <= 4 ? g_coatLen : 0]);
            break;
        }
        if (it.ptr == &g_coatLen) {   // v1.155
            static const char* w[5] = { "Retail", "Jacket", "Jacket", "Jacket", "2004 Beta (long)" };   // v1.163: 1 / 2 read as 3
            int x = *(int*)it.ptr; snprintf(out, n, "%s", (x >= 0 && x <= 4) ? w[x] : "?"); break;
        }
        if (it.ptr == &g_pjOwn) {   // v1.118
            snprintf(out, n, "%s", *(int*)it.ptr ? "Keep their own" : "Use my outfit"); break;
        }
        if (it.ptr == &g_pcSkin) {   // v1.10
            static const char* w[5] = { "Game's choice", "None", "GS", "1990 (EB)", "WM" };
            int x = *(int*)it.ptr; snprintf(out, n, "%s", (x >= 0 && x <= 4) ? w[x] : "?"); break;
        }
        if (it.ptr == &g_bodiesKept) {   // v1.168
            static const char* w[4] = { "Game (10)", "20", "30", "All" };
            int x = *(int*)it.ptr; snprintf(out, n, "%s", (x >= 0 && x <= 3) ? w[x] : "?"); break;
        }
        if (it.ptr == &g_frameCap) {   // v1.167
            int x = *(int*)it.ptr; if (x <= 0 || x > 4) snprintf(out, n, "Off"); else snprintf(out, n, "%d fps", kFrameCapFps[x]); break;
        }
        if (it.ptr == &g_bwFilter || it.ptr == &g_bwSlaughter) {   // v1.13
            static const char* w[3] = { "Off", "On", "Game / other mods" };
            int x = *(int*)it.ptr; snprintf(out, n, "%s", (x >= 0 && x <= 2) ? w[x] : "?"); break;
        }
        if (it.ptr == &g_blackColt) {   // v1.46
            snprintf(out, n, "%s", *(int*)it.ptr ? "04 Movie" : "Original"); break;
        }
        if (it.ptr == &g_presetShown) {   // v1.40
            int k = PresetActive(); snprintf(out, n, "%s", k < 0 ? "Custom" : kTablesNames[k]); break;
        }
        if (it.ptr == &g_tablesSel) {   // v1.40
            int x = *(int*)it.ptr; if (x < 0 || x > 2) x = 2;
            snprintf(out, n, "%s%s", kTablesNames[x], !TablesFileThere(x) ? " (not installed)" : x != g_tablesLoaded ? " (after restart)" : ""); break;
        }
        if (it.ptr == &g_interKillScore) {   // v0.66
            static const char* w[4] = { "Unchanged", "Penalty", "No penalty", "Bonus" };
            int x = *(int*)it.ptr; snprintf(out, n, "%s", (x >= 0 && x <= 3) ? w[x] : "?"); break;
        }
        if (it.ptr == &g_goreGunHeads) {   // v0.48.1
            static const char* w[4] = { "Normal", "Random 50-50", "Off", "Critical hits" };   // v0.50.8: + Critical
            int x = *(int*)it.ptr; snprintf(out, n, "%s", (x >= 0 && x <= 3) ? w[x] : "?"); break;
        }
        if (it.ptr == &g_goreWorld) {   // v0.46
            static const char* w[3] = { "Normal (125)", "Large (300)", "Huge (600)" };
            int v = *(int*)it.ptr; snprintf(out, n, "%s", (v >= 0 && v <= 2) ? w[v] : "?"); break;
        }
        if (it.ptr == &g_goreStumps) {   // v0.77
            static const char* s[3] = { "Original", "Restored", "Random variation" };
            int v = *(int*)it.ptr; snprintf(out, n, "%s", (v >= 0 && v <= 2) ? s[v] : "?"); break;
        }
        if (it.ptr == &g_goreHeads || it.ptr == &g_goreBullet) {   // v0.44: named values
            static const char* h[3] = { "Off", "Random 50-50", "Always" }, *b[4] = { "Normal", "Bigger", "Heavy", "Normal + splat" };
            int v = *(int*)it.ptr; bool hd = it.ptr == &g_goreHeads; const char** k = hd ? h : b;
            snprintf(out, n, "%s", (v >= 0 && v <= (hd ? 2 : 3)) ? k[v] : "?"); break;
        }
        snprintf(out, n, "%d", *(int*)it.ptr); break;
    case EK_BOOL:   snprintf(out, n, "%s", *(bool*)it.ptr ? "On" : "Off"); break;
    case EK_TOGGLE: snprintf(out, n, "%s", *(int*)it.ptr ? "On" : "Off"); break;
    case EK_STYLE:  { int v = *(int*)it.ptr; snprintf(out, n, "%s", (v >= 0 && v <= 4) ? kStyleShow[v] : "?"); } break;
    case EK_BIND: case EK_BIND_HOSTAGE: {
        int a = ActionOf(*(Target*)it.ptr);
        if (a == 0 && it.kind == EK_BIND_HOSTAGE) snprintf(out, n, "Same as normal");
        else if (a >= 0) snprintf(out, n, "%s", kActions[a].label);
        else { char k[48]; TargetText(*(Target*)it.ptr, k, sizeof(k)); snprintf(out, n, "%s (from the ini)", k); }
    } break;
    default: out[0] = 0;
    }
}
static void EnhIniValue(const EnhItem& it, char* out, size_t n)     // as written to the ini
{
    switch (it.kind) {
    case EK_BOOL:   snprintf(out, n, "%d", *(bool*)it.ptr ? 1 : 0); break;
    case EK_INT:    snprintf(out, n, "%d", *(int*)it.ptr); break;   // v0.35.2: numbers, never the shown names (ComboHud saved "Misaligned" -> read back as 0)
    case EK_TOGGLE: snprintf(out, n, "%d", *(int*)it.ptr ? 1 : 0); break;
    case EK_STYLE:  { int v = *(int*)it.ptr; snprintf(out, n, "%s", (v >= 0 && v <= 4) ? kStyleNames[v] : "Auto"); } break;
    case EK_BIND: case EK_BIND_HOSTAGE: {
        int a = ActionOf(*(Target*)it.ptr);
        snprintf(out, n, "%s", a >= 0 ? kActions[a].token : "");
    } break;
    default: EnhValueText(it, out, n);
    }
}
static void EnhChange(const EnhItem& it, int dir, int mult = 1)   // dir -1 / +1, mult = held-long speed-up
{
    switch (it.kind) {
    case EK_FLOAT: {
        float* v = (float*)it.ptr;
        float k = powf(10.0f, (float)it.dec);
        float nv = roundf((*v + it.step * dir * mult) * k) / k;
        if (nv < it.lo) nv = it.lo; if (nv > it.hi) nv = it.hi;
        if (nv != *v) { *v = nv; g_enhDirty = true; }
    } break;
    case EK_INT: {
        if (it.ptr == &g_mixSkull || it.ptr == &g_mixShirt || (it.ptr >= (void*)&g_mixSel[0] && it.ptr < (void*)&g_mixSel[kMixMax])) {   // v1.58
            int cnt = it.ptr == &g_mixSkull ? (int)g_libSkulls.size() + 2 : it.ptr == &g_mixShirt ? (int)g_libShirts.size() + 1
                    : ((int*)it.ptr - g_mixSel) < (int)g_libParts.size() ? (int)g_libParts[(int*)it.ptr - g_mixSel].styles.size() + 2 : 1;   // + "None"
            int* v = (int*)it.ptr; *v = ((*v + dir) % cnt + cnt) % cnt;
            DWORD t0 = GetTickCount();
            CostumeChanged(false); g_enhDirty = true;
            char m[96], val[64]; EnhValueText(it, val, sizeof(val));
            snprintf(m, sizeof(m), "%s: %s%s", it.label, val, GetTickCount() - t0 > 300 ? "  (new pictures converted)" : "");
            EnhStatus(m);
            break;
        }
        if (it.ptr == &g_costumeSel) {   // v1.12: wraps round, applies at once
            g_costumeSel = CostumeStep(g_costumeSel, dir);           // v1.23: look-alikes for the current outfit once
            MixReset();                                              // v1.58: Mix parts start fresh on another kit
            CostumeChanged(false); g_enhDirty = true;
            int tee = 0, coat = 0;
            char m[128];
            if (g_costumeSel) { CostumeCount(g_costumeNames[g_costumeSel - 1].c_str(), &tee, &coat); snprintf(m, sizeof(m), "%s: %d T-shirt + %d coat pictures", g_costumeNames[g_costumeSel - 1].c_str(), tee, coat); }
            else snprintf(m, sizeof(m), "Level files");
            EnhStatus(m);
            break;
        }
        if (it.ptr == &g_costumeSkulls) {   // v1.19: applies at once
            g_costumeSkulls = g_costumeSkulls ? 0 : 1; g_enhDirty = true;
            g_costumeCache.clear(); CostumeChanged(false);
            break;
        }
        if (it.ptr == &g_costumeHudSkull) {   // v1.139: applies at once (the re-upload puts the game's picture back)
            g_costumeHudSkull = g_costumeHudSkull ? 0 : 1; g_enhDirty = true;
            g_costumeCache.clear(); CostumeChanged(false);
            break;
        }
        if (it.ptr == &g_coatLen || it.ptr == &g_mixCoat) {   // v1.163: only Retail / Jacket / 2004 Beta (+ "kit's own" for Mix)
            static const int oc[3] = { 0, 3, 4 }, om[4] = { 0, 1, 4, 5 };
            const int* o = it.ptr == &g_coatLen ? oc : om; int cnt = it.ptr == &g_coatLen ? 3 : 4;
            int* v = (int*)it.ptr; int cur = it.ptr == &g_coatLen ? CoatLenFix(*v) : (*v > 0 ? CoatLenFix(*v - 1) + 1 : 0);
            int pos = 0; for (int i = 0; i < cnt; ++i) if (o[i] == cur) pos = i;
            int np = pos + dir; if (np < 0) np = 0; if (np > cnt - 1) np = cnt - 1;
            if (o[np] != *v) { *v = o[np]; g_enhDirty = true; }
            break;
        }
        if (it.ptr == &g_goreBullet) {   // v0.46.3: menu order Normal, Normal + splat, Bigger, Heavy (saved values unchanged)
            static const int order[4] = { 0, 3, 1, 2 };
            int pos = 0; for (int i = 0; i < 4; ++i) if (order[i] == g_goreBullet) pos = i;
            int np = pos + dir; if (np < 0) np = 0; if (np > 3) np = 3;
            if (order[np] != g_goreBullet) { g_goreBullet = order[np]; g_enhDirty = true; }
            break;
        }
        int* v = (int*)it.ptr; int nv = *v + dir;
        if (nv < (int)it.lo) nv = (int)it.lo; if (nv > (int)it.hi) nv = (int)it.hi;
        if (nv != *v) { *v = nv; g_enhDirty = true; }
    } break;
    case EK_BOOL:   *(bool*)it.ptr = !*(bool*)it.ptr; g_enhDirty = true; break;
    case EK_TOGGLE: *(int*)it.ptr = *(int*)it.ptr ? 0 : 1; g_enhDirty = true; break;
    case EK_STYLE:  { int* v = (int*)it.ptr; *v = (*v + dir + 5) % 5; g_enhDirty = true; } break;
    case EK_BIND: case EK_BIND_HOSTAGE: {
        Target* t = (Target*)it.ptr;
        int a = ActionOf(*t);
        a = a < 0 ? 0 : (a + dir + kActionCount) % kActionCount;
        *t = kActions[a].t;
        g_enhDirty = true;
    } break;
    case EK_ACTION:
        if (it.ptr) {                                   // v0.29.1: action items call their function
            ((void (*)())it.ptr)();
            char s[48];                                 // v0.50.1: each action its own message
            if (it.ptr == (void*)SavePosition) snprintf(s, sizeof(s), "Position saved");
            else if (it.ptr == (void*)LoadPosition) snprintf(s, sizeof(s), g_tpHave ? "Moved to the saved position" : "No position saved yet");
            else if (it.ptr == (void*)CostumeReloadAction) snprintf(s, sizeof(s), LibOn() ? "%d kit(s) found" : "%d costume(s) found", (int)g_costumeNames.size());
            else if (it.ptr == (void*)LibSaveKitAction || it.ptr == (void*)LibOverwriteKitAction) snprintf(s, sizeof(s), "%s", g_enhStatus);
            else if (it.ptr == (void*)LogPlayerPosition) snprintf(s, sizeof(s), "Position #%d written to the log", g_posLogCount);
            else s[0] = 0;
            if (s[0]) EnhStatus(s);
        }
        else if (!g_cfg.rumble) EnhStatus("Rumble is off");
        else { Rumble(0.6f, 0.8f, 350, "menu test"); EnhStatus("Rumble test"); }
        break;
    }
    if (it.ptr == &g_cfg.rumble || it.ptr == &g_cfg.rumbleStrength) { /* nothing to restart: read live */ }
}

// ---- the ini: replace only the value of a key, keep alignment and comments
struct IniText {
    std::vector<std::string> lines;
    std::string eol = "\r\n";
    bool endsWithEol = true;
    bool Load(const char* path) {
        FILE* f = fopen(path, "rb");
        if (!f) return false;
        std::string all; char buf[4096]; size_t n;
        while ((n = fread(buf, 1, sizeof(buf), f)) > 0) all.append(buf, n);
        fclose(f);
        eol = all.find("\r\n") != std::string::npos ? "\r\n" : "\n";
        endsWithEol = !all.empty() && all.back() == '\n';
        size_t p = 0;
        while (p < all.size()) {
            size_t e = all.find('\n', p);
            std::string l = all.substr(p, e == std::string::npos ? std::string::npos : e - p);
            if (!l.empty() && l.back() == '\r') l.pop_back();
            lines.push_back(l);
            if (e == std::string::npos) break;
            p = e + 1;
        }
        return true;
    }
    static std::string Trim(const std::string& s) {
        size_t a = s.find_first_not_of(" \t"); if (a == std::string::npos) return "";
        size_t b = s.find_last_not_of(" \t"); return s.substr(a, b - a + 1);
    }
    void Set(const char* sec, const char* key, const char* val, const char* comment = nullptr) {
        int start = -1, end = (int)lines.size();
        for (int i = 0; i < (int)lines.size(); ++i) {
            std::string t = Trim(lines[i]);
            if (t.empty() || t[0] != '[') continue;
            if (start >= 0) { end = i; break; }
            size_t e = t.find(']');
            std::string name = t.substr(1, e == std::string::npos ? std::string::npos : e - 1);
            if (!_stricmp(Trim(name).c_str(), sec)) start = i;
        }
        if (start < 0) {
            if (!lines.empty() && !Trim(lines.back()).empty()) lines.push_back("");
            lines.push_back(std::string("[") + sec + "]");
            lines.push_back(std::string(key) + "=" + val);
            return;
        }
        for (int i = start + 1; i < end; ++i) {
            std::string& L = lines[i];
            size_t p = L.find_first_not_of(" \t");
            if (p == std::string::npos || L[p] == ';' || L[p] == '#') continue;
            size_t eq = L.find('=', p);
            if (eq == std::string::npos) continue;
            if (_stricmp(Trim(L.substr(p, eq - p)).c_str(), key)) continue;
            std::string rest = L.substr(eq + 1);
            size_t c = rest.find_first_of(";#");
            std::string tail = c == std::string::npos ? "" : rest.substr(c);
            if (comment) tail = std::string("; ") + comment;                      // v0.22: binding rows get a new comment
            if (tail.empty()) { L = L.substr(0, eq + 1) + val; return; }
            std::string field = val;
            int col = c == std::string::npos ? 23 - (int)(eq + 1) : (int)c;   // new comments line up at column 24
            if (col < 1) col = 1;
            if ((int)field.size() < col) field.append(col - field.size(), ' '); else field += ' ';
            L = L.substr(0, eq + 1) + field + tail;
            return;
        }
        int at = end;
        while (at - 1 > start && Trim(lines[at - 1]).empty()) --at;
        std::string nl = std::string(key) + "=" + val;
        if (comment) { if (nl.size() < 23) nl.append(23 - nl.size(), ' '); else nl += ' '; nl += std::string("; ") + comment; }
        lines.insert(lines.begin() + at, nl);
    }
    bool Has(const char* sec, const char* key) const {   // v1.168
        bool in = false;
        for (const std::string& raw : lines) {
            std::string t = Trim(raw);
            if (t.empty() || t[0] == ';' || t[0] == '#') continue;
            if (t[0] == '[') { size_t e = t.find(']'); in = !_stricmp(Trim(t.substr(1, e == std::string::npos ? std::string::npos : e - 1)).c_str(), sec); continue; }
            size_t eq = t.find('=');
            if (in && eq != std::string::npos && !_stricmp(Trim(t.substr(0, eq)).c_str(), key)) return true;
        }
        return false;
    }
    bool Save(const char* path) {
        std::string tmp = std::string(path) + ".tmp";
        FILE* f = fopen(tmp.c_str(), "wb");
        if (!f) return false;
        for (size_t i = 0; i < lines.size(); ++i) {
            fwrite(lines[i].data(), 1, lines[i].size(), f);
            if (i + 1 < lines.size() || endsWithEol) fwrite(eol.data(), 1, eol.size(), f);
        }
        bool ok = fclose(f) == 0;
        return ok && MoveFileExA(tmp.c_str(), path, MOVEFILE_REPLACE_EXISTING);
    }
};

static bool EnhSave()
{
    char ini[MAX_PATH]; snprintf(ini, sizeof(ini), "%s\\ExtendedCut.ini", g_dir);
    IniText t;
    if (!t.Load(ini)) { Log("enhancements: could not read %s", ini); return false; }
    if (!g_enhBackupDone) {
        char bak[MAX_PATH]; snprintf(bak, sizeof(bak), "%s\\ExtendedCut.ini.bak", g_dir);
        if (CopyFileA(ini, bak, FALSE)) { g_enhBackupDone = true; Log("enhancements: old ini kept as ExtendedCut.ini.bak"); }
    }
    for (int i = 0; i < kEnhCount; ++i) {
        const EnhItem& it = kEnh[i];
        if (!it.section) continue;
        char v[32]; EnhIniValue(it, v, sizeof(v));
        if (it.kind == EK_BIND || it.kind == EK_BIND_HOSTAGE) {
            // v0.22: a binding row is written only when it differs from the file (keeps your own comments)
            char cur[64]; GetPrivateProfileStringA(it.section, it.key, "", cur, sizeof(cur), ini);
            int a = ActionOf(*(Target*)it.ptr);
            if (a < 0 || SameTarget(ParseTarget(cur), *(Target*)it.ptr)) continue;
            const char* note = (a == 0 && it.kind == EK_BIND_HOSTAGE) ? "same as normal (set in the menu)" : kActions[a].label;
            char c2[80]; snprintf(c2, sizeof(c2), "%s%s", note, a == 0 && it.kind == EK_BIND_HOSTAGE ? "" : " (set in the menu)");
            t.Set(it.section, it.key, v, c2);
            Log("enhancements: %s %s = %s", it.section, it.key, v);
            continue;
        }
        t.Set(it.section, it.key, v);
    }
    t.Set("Costume", "Costume", g_costumeWanted);   // v1.12: by name (folders come and go)
    if (LibOn()) {                                   // v1.58: Mix parts by name
        std::string sk, sh, parts = MixNames(&sk, &sh);
        t.Set("Costume", "MixParts", parts.c_str()); t.Set("Costume", "MixSkull", sk.c_str()); t.Set("Costume", "MixShirt", sh.c_str());
        char mc[8]; snprintf(mc, sizeof(mc), "%d", g_mixCoat); t.Set("Costume", "MixCoatLength", mc);   // v1.157
    }
    {   // v1.168 (user had to type BodiesStay by hand - players copy only the new .asi): every setting of the built-in
        // ExtendedCut_defaults.ini that this ini lacks is added with its default value + comment, so the file always
        // lists everything. Button sections (Buttons / Interrogation / Hostage / Menu) are skipped: a missing button there means "not bound".
        std::string all = kDefaultsIni, sec; int added = 0;
        size_t p = 0;
        while (p < all.size()) {
            size_t e = all.find('\n', p); std::string l = all.substr(p, e == std::string::npos ? std::string::npos : e - p);
            p = e == std::string::npos ? all.size() : e + 1;
            std::string tl = IniText::Trim(l);
            if (tl.empty() || tl[0] == ';' || tl[0] == '#') continue;
            if (tl[0] == '[') { size_t q = tl.find(']'); sec = IniText::Trim(tl.substr(1, q == std::string::npos ? std::string::npos : q - 1)); continue; }
            if (sec.empty() || !_stricmp(sec.c_str(), "Buttons") || !_stricmp(sec.c_str(), "Interrogation") || !_stricmp(sec.c_str(), "Hostage") || !_stricmp(sec.c_str(), "Menu")) continue;
            size_t eq = tl.find('='); if (eq == std::string::npos) continue;
            std::string key = IniText::Trim(tl.substr(0, eq)), rest = tl.substr(eq + 1), val, com;
            size_t c = rest.find_first_of(";#");
            val = IniText::Trim(c == std::string::npos ? rest : rest.substr(0, c));
            if (c != std::string::npos) { com = IniText::Trim(rest.substr(c + 1)); }
            if (key.empty() || t.Has(sec.c_str(), key.c_str())) continue;
            t.Set(sec.c_str(), key.c_str(), val.c_str(), com.empty() ? nullptr : com.c_str());
            ++added;
        }
        if (added) Log("enhancements: %d setting(s) this ini did not list were added with their defaults", added);
    }
    bool ok = t.Save(ini);
    Log("enhancements: settings %s ExtendedCut.ini", ok ? "saved to" : "could NOT be saved to");
    ResolutionSave();   // v0.42
    return ok;
}
// v0.42: the resolution choice goes into the widescreen fix's ini (ResX / ResY; empty = desktop), read at the next
// start. The game itself reads "Resolution Width / Height" from the registry, but the widescreen fix overrides that.
static bool ResolutionIni(char* out)
{
    char exe[MAX_PATH]; GetModuleFileNameA(NULL, exe, MAX_PATH); if (char* q = strrchr(exe, '\\')) *q = 0;
    const char* rel[] = { "scripts\\Widescreen Fix\\ThePunisher.WidescreenFix.ini", "scripts\\ThePunisher.WidescreenFix.ini",
                          "ThePunisher.WidescreenFix.ini", "scripts\\ThePunisher.FusionFix.ini", "scripts\\Widescreen Fix\\ThePunisher.FusionFix.ini" };
    for (const char* r : rel) {
        snprintf(out, MAX_PATH, "%s\\%s", exe, r);
        if (GetFileAttributesA(out) != INVALID_FILE_ATTRIBUTES) return true;
    }
    return false;
}
static void ResolutionSave()
{
    if (g_resIdx == g_resSaved || g_resIdx <= 0 || g_resIdx >= kResCount) { g_resSaved = g_resIdx; return; }
    char path[MAX_PATH];
    if (!ResolutionIni(path)) { EnhStatus("Widescreen Fix ini not found - resolution not changed"); Log("resolution: no widescreen fix ini found"); return; }
    char w[16] = "", h[16] = "";
    if (kRes[g_resIdx].w > 0) { snprintf(w, sizeof(w), "%d", kRes[g_resIdx].w); snprintf(h, sizeof(h), "%d", kRes[g_resIdx].h); }
    bool ok = WritePrivateProfileStringA("MAIN", "ResX", w, path) && WritePrivateProfileStringA("MAIN", "ResY", h, path);
    Log("resolution: %s -> %s (ResX=%s ResY=%s) %s", kRes[g_resIdx].name, path, w, h, ok ? "saved" : "FAILED");
    EnhStatus(ok ? "Resolution saved - restart the game to use it" : "Could not write the Widescreen Fix ini");
    if (ok) g_resSaved = g_resIdx;
}
// v0.43.1: at every start (in DllMain, before the game makes its window): if the Widescreen Fix ini asks for a size the
// current screen cannot show (bigger than the desktop, or not in the display mode list) - e.g. 1600x900 saved while
// docked, then started in handheld 1280x800 - the game would hang. Then ResX / ResY are cleared (= desktop / Auto) and
// the menu choice goes back to "Auto (screen size)". Values 0 / empty = Auto already.
static void ResolutionStartupCheck(const char* ourIni)
{
    char path[MAX_PATH];
    if (!ResolutionIni(path)) return;
    int w = (int)GetPrivateProfileIntA("MAIN", "ResX", 0, path), h = (int)GetPrivateProfileIntA("MAIN", "ResY", 0, path);
    if (w <= 0 || h <= 0) { Log("resolution: widescreen fix uses the desktop size (ResX=%d ResY=%d)", w, h); return; }
    DEVMODEA cur = {}; cur.dmSize = sizeof(cur);
    if (!EnumDisplaySettingsA(NULL, ENUM_CURRENT_SETTINGS, &cur)) { Log("resolution: cannot read the screen size - %dx%d kept", w, h); return; }
    bool listed = false;
    DEVMODEA m = {}; m.dmSize = sizeof(m);
    for (DWORD i = 0; EnumDisplaySettingsA(NULL, i, &m); ++i)
        if ((int)m.dmPelsWidth == w && (int)m.dmPelsHeight == h) { listed = true; break; }
    bool fits = w <= (int)cur.dmPelsWidth && h <= (int)cur.dmPelsHeight;
    if (listed && fits) { Log("resolution: %dx%d ok on this screen (%lux%lu)", w, h, cur.dmPelsWidth, cur.dmPelsHeight); return; }
    bool ok = WritePrivateProfileStringA("MAIN", "ResX", "", path) && WritePrivateProfileStringA("MAIN", "ResY", "", path);
    Log("resolution: %dx%d is not available on this screen (%lux%lu, %s) -> widescreen fix set back to desktop size %s",
        w, h, cur.dmPelsWidth, cur.dmPelsHeight, fits ? "not in the mode list" : "bigger than the screen", ok ? "(saved)" : "(WRITE FAILED)");
    if (ok && ourIni) {
        g_resIdx = g_resSaved = 1;   // "Auto (screen size)"
        WritePrivateProfileStringA("Display", "Resolution", "1", ourIni);
    }
}

// v0.20.2: X = back to your defaults. The defaults are ExtendedCut_defaults.ini next to the plugin: made
// once, as a copy of ExtendedCut.ini, the first time this version starts (before the menu ever saves).
// Saving from the menu never touches it, so X always returns to the same values. To make other values
// your defaults, edit that file or delete it (the next start copies the current ExtendedCut.ini again).
static void DefaultsPath(char* out) { snprintf(out, MAX_PATH, "%s\\ExtendedCut_defaults.ini", g_dir); }
static void EnsureDefaultsFile()
{
    char ini[MAX_PATH], def[MAX_PATH];
    snprintf(ini, sizeof(ini), "%s\\ExtendedCut.ini", g_dir); DefaultsPath(def);
    if (GetFileAttributesA(def) != INVALID_FILE_ATTRIBUTES) { Log("enhancements: defaults from ExtendedCut_defaults.ini"); return; }
    if (CopyFileA(ini, def, TRUE)) Log("enhancements: ExtendedCut_defaults.ini made from your current ExtendedCut.ini");
    else Log("enhancements: could not make ExtendedCut_defaults.ini");
}
static bool EnhItemFromIni(const EnhItem& it, const char* path)
{
    if (!it.section) return false;
    char buf[64];
    GetPrivateProfileStringA(it.section, it.key, "", buf, sizeof(buf), path);
    if (it.kind == EK_BIND || it.kind == EK_BIND_HOSTAGE) { *(Target*)it.ptr = ParseTarget(buf); return true; }
    for (char* c = buf; *c; ++c) if (*c == ';' || *c == '#' || *c == ' ' || *c == '\t') { *c = 0; break; }
    if (!buf[0]) return false;
    switch (it.kind) {
    case EK_FLOAT: { float v = (float)atof(buf); if (v < it.lo) v = it.lo; if (v > it.hi) v = it.hi; *(float*)it.ptr = v; } break;
    case EK_INT:   {
        int v = atoi(buf);
        if (it.ptr == &g_betaComboHud) v = !_stricmp(buf, "Misaligned") ? 1 : !_stricmp(buf, "Aligned") ? 2 : v;   // v0.35.2
        if (v < (int)it.lo) v = (int)it.lo; if (v > (int)it.hi) v = (int)it.hi; *(int*)it.ptr = v;
    } break;
    case EK_BOOL:   *(bool*)it.ptr = atof(buf) != 0; break;
    case EK_TOGGLE: *(int*)it.ptr = atoi(buf) ? 1 : 0; break;
    case EK_STYLE: {
        int v = 4;
        for (int k = 0; k < 5; ++k) if (!_stricmp(buf, kStyleNames[k])) v = k;
        *(int*)it.ptr = v;
    } break;
    default: return false;
    }
    return true;
}
// v1.00: X resets only the highlighted setting (user Nov 20: the old X reset EVERY setting on every page at once)
static void EnhResetOne(const EnhItem& it)
{
    // v1.61 (user, Deck): X on a Mix parts row said "This setting has no default" - its default is the KIT's own part
    if (it.ptr == &g_mixCoat) { g_mixCoat = 0; g_enhDirty = true; EnhStatus("Coat length back to the kit's"); return; }   // v1.157
    if (it.ptr == &g_mixSkull || it.ptr == &g_mixShirt || (it.ptr >= (void*)&g_mixSel[0] && it.ptr < (void*)&g_mixSel[kMixMax])) {
        if (*(int*)it.ptr != 0) { *(int*)it.ptr = 0; CostumeChanged(false); g_enhDirty = true; }
        const char* l = it.label ? it.label : "Part"; while (*l == ' ') ++l;
        char m[128]; snprintf(m, sizeof(m), "%s back to the kit's", l); EnhStatus(m);
        return;
    }
    char def[MAX_PATH]; DefaultsPath(def);
    if (GetFileAttributesA(def) == INVALID_FILE_ATTRIBUTES) { EnhStatus("No ExtendedCut_defaults.ini found"); return; }
    if (!EnhItemFromIni(it, def)) { EnhStatus("This setting has no default"); return; }
    g_enhDirty = true;
    char m[128]; snprintf(m, sizeof(m), "%s back to its default", it.label ? it.label : "Setting"); EnhStatus(m);
    Log("enhancements: '%s' reset from ExtendedCut_defaults.ini", it.label ? it.label : "?");
}
static void EnhResetDefaults()
{
    char def[MAX_PATH]; DefaultsPath(def);
    if (GetFileAttributesA(def) == INVALID_FILE_ATTRIBUTES) { EnhStatus("No ExtendedCut_defaults.ini found"); return; }
    int n = 0;
    for (int i = 0; i < kEnhCount; ++i) if (EnhItemFromIni(kEnh[i], def)) ++n;
    g_enhDirty = true;
    EnhStatus("All settings back to your defaults");
    Log("enhancements: %d settings reset from ExtendedCut_defaults.ini", n);
}

// ---- open / close / input (called from SendKeys every frame)
static bool PausedInLevel()
{
    return *(volatile BYTE*)kPaused != 0 && (*(volatile BYTE*)kLevelFlags & 1) != 0;
}
static bool PlainPause()
{
    if (!PausedInLevel() || g_menuActive || GetTickCount() - g_lastPopup < 250) return false;
    if (g_pauseEveryFrame) return GetTickCount() - g_lastPauseDraw < 250;   // the pause screen is being drawn
    return true;
}
// v1.13: while the Extended menu is open the game gets no keyboard key presses (its window procedure feeds them to
// its own menus, e.g. Esc left the pause screen under our menu). Esc / Backspace on the keyboard close our menu.
// Key releases still pass (no stuck keys). Alt combos (WM_SYSKEYDOWN) are not touched.
static WNDPROC g_ecPrevWndProc = nullptr;
static HWND    g_ecWnd = nullptr;
static volatile bool g_kbClose = false;
static LRESULT CALLBACK EcWndProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (!g_enhOpen && WalkSwallow(m, w)) return 0;              // v1.150: walk key
    if (g_photo && !g_enhOpen && !PhotoHeld() && (m == WM_KEYDOWN || m == WM_CHAR) && w != VK_ESCAPE && w != 27
        && w != VK_PAUSE && !(g_cfg.map[P_START].kind == T_KEY && (int)w == g_cfg.map[P_START].value)   // v1.22: Pause and
        && !(g_cfg.map[P_BACK].kind == T_KEY && (int)w == g_cfg.map[P_BACK].value))                     // the Start / Back keys pause
        return 0;                                        // v1.21: photo mode keys do not move / shoot the Punisher
    if (g_enhOpen && g_nameEdit && (m == WM_KEYDOWN || m == WM_CHAR)) {     // v1.62: typing a kit name
        // the key itself is turned into a character here (the game's message loop may never make WM_CHAR)
        if (m == WM_KEYDOWN) {
            int k = w == VK_UP ? KB_UP : w == VK_DOWN ? KB_DOWN : w == VK_LEFT ? KB_LEFT : w == VK_RIGHT ? KB_RIGHT : -1;
            if (k >= 0) InterlockedIncrement(&g_kbPress[k]);
            else if (w == VK_BACK || w == VK_DELETE) NameQueue(8);
            else if (w == VK_RETURN) NameQueue(13);
            else if (w == VK_ESCAPE) NameQueue(27);
            else {
                BYTE ks[256] = {}; WORD ch = 0;
                if (GetKeyboardState(ks) && ToAscii((UINT)w, (UINT)((l >> 16) & 0xFF), ks, &ch, 0) == 1) NameQueue((char)ch);
            }
        }
        return 0;
    }
    if (g_enhOpen && (m == WM_KEYDOWN || m == WM_CHAR)) {
        if (m == WM_KEYDOWN) {                           // v1.48: keyboard menu (held arrows repeat, the rest do not)
            bool rep = (l & (1 << 30)) != 0; int k = -1;
            switch (w) {
            case VK_UP:    case 'W': k = KB_UP; break;
            case VK_DOWN:  case 'S': k = KB_DOWN; break;
            case VK_LEFT:  case 'A': k = KB_LEFT; break;
            case VK_RIGHT: case 'D': k = KB_RIGHT; break;
            case VK_RETURN: case VK_SPACE: if (!rep) k = KB_A; break;
            case VK_ESCAPE: case VK_BACK:  if (!rep) k = KB_B; break;
            case 'R': case VK_DELETE:      if (!rep) k = KB_X; break;
            case 'Q': case VK_PRIOR:       if (!rep) k = KB_LB; break;
            case 'E': case VK_NEXT:        if (!rep) k = KB_RB; break;
            case VK_TAB: if (!rep) k = (GetKeyState(VK_SHIFT) & 0x8000) ? KB_LT : KB_RT; break;
            }
            if (g_menuKeyVk && (int)w == g_menuKeyVk && !rep) k = KB_B;   // the open key closes it again (like Y)
            if (k >= 0) InterlockedIncrement(&g_kbPress[k]);
        }
        return 0;
    }
    return CallWindowProcA(g_ecPrevWndProc, h, m, w, l);
}
static void EcHookWindow()
{
    HWND w = GetActiveWindow(); if (!w) w = GetForegroundWindow();
    if (!w || w == g_ecWnd) return;
    DWORD pid = 0; GetWindowThreadProcessId(w, &pid);
    if (pid != GetCurrentProcessId()) return;
    WNDPROC prev = (WNDPROC)SetWindowLongPtrA(w, GWLP_WNDPROC, (LONG_PTR)EcWndProc);
    if (!prev) { Log("menu: keyboard filter not installed (%lu)", GetLastError()); return; }
    g_ecPrevWndProc = prev; g_ecWnd = w;
    Log("menu: keyboard filter on the game window (keys do not reach the game while the Extended menu is open)");
}
static void EnhIgnoreHeld() { for (int i = 0; i < P_COUNT; ++i) if (g_raw[i]) g_padIgnore[i] = true; }
static void EnhOpen()
{
    EcHookWindow();                                 // v1.13
    g_kbClose = false;
    g_mcShow = false; g_mcUsed = false; g_mcX = 640.0f; g_mcY = 400.0f;   // v1.151: cursor hidden until the mouse moves
    InterlockedExchange(&g_mcDx, 0); InterlockedExchange(&g_mcDy, 0); InterlockedExchange(&g_mcWheel, 0);
    InterlockedExchange(&g_mcLeft, 0); InterlockedExchange(&g_mcRight, 0);
    g_enhOpen = true;
    EnhIgnoreHeld();
    memset(g_down, 0, sizeof(g_down)); g_rx = g_ry = g_rxLin = g_ryLin = 0;
    if (!g_enhStateLoaded) EnhStateLoad();          // v0.56: back where you were
    if (!EnhPageShown(g_enhPage)) { g_enhPage = 0; g_enhSel = 0; }
    { static int vis[kEnhCount]; int n = EnhVisible(g_enhPage, vis); if (g_enhSel >= n) g_enhSel = 0; }
    g_enhStatus[0] = 0;
    RECT rc = {}; HWND w = GetActiveWindow(); if (w) GetClientRect(w, &rc);
    DWORD sx = 0, sy = 0; bool sc = PickScale(&sx, &sy);
    int font = EnhFont(), h = -1;
    __try { h = ((int (__cdecl*)(int))0x5185B0)(font); } __except (1) { h = -1; }
    Log("enhancements menu opened (window %ldx%ld, font %d height %d, text scale %s %08X %08X; "
        "pause-screen hook %d site(s) %lu calls%s, hint hook %d site(s) %lu calls, %lu game texts)",
        rc.right, rc.bottom, font, h, sc ? "" : "NOT SEEN", sx, sy, g_hookedPause, g_pauseCalls,
        g_pauseEveryFrame ? " every frame" : "", g_hookedHint, g_hintCalls, g_textCalls);
}
// v0.31.5: the Options paper is the gui element "op_menu_bg" (object 0x74B4B8, built by 0x4779B0). Its rectangle
// from gui.tbl lives at +0x2C x, +0x30 y, +0x34 w, +0x38 h (screen pixels in the chosen resolution block). While
// the Extended Cut menu is open from Options the paper is stretched over the whole menu, then put back.
static void OptionsPaperBig(bool big)
{
    static int saved[4]; static bool have = false;
    volatile int* r = (volatile int*)(0x74B4B8 + 0x2C);
    __try {
        if (big) {
            if (!have) { for (int i = 0; i < 4; ++i) saved[i] = r[i]; have = true; }
            RECT rc = {}; HWND w = GetActiveWindow(); if (!w) w = GetForegroundWindow();
            int W = 1280, H = 800;
            if (w && GetClientRect(w, &rc) && rc.right >= 320 && rc.bottom >= 240) { W = rc.right; H = rc.bottom; }
            static bool logged = false;
            if (!logged) { logged = true; Log("options: paper rect was %d %d %d %d (window %dx%d)", saved[0], saved[1], saved[2], saved[3], W, H); }
            r[2] = W - 2 * saved[0];                  // same margins as the game's panel: left = right
            r[3] = H * 90 / 100 - saved[1];           // down to 90 % of the screen
        } else if (have) {
            for (int i = 0; i < 4; ++i) r[i] = saved[i];
            have = false;
        }
    } __except (1) { Log("options: paper rect not reachable"); }
}
// v1.153: the keyboard key (F2) also works DURING PLAY - many keyboards have no Pause key, and Esc is the game's
// own in-game menu. F2 taps the game's Pause key (scan 0x45, like the pad's Start), the menu opens as soon as the
// plain pause screen is up; closing a menu opened this way taps Pause again (back to the game).
static int   g_pauseTap = 0;            // 1 = Pause key is down (released on the next update)
static DWORD g_kbOpenWait = 0;          // F2 pressed in play: open the menu when the pause screen shows (until this time)
static bool  g_kbAutoPaused = false;    // the open menu paused the game itself -> unpause on close
static void TapPauseKey() { GameKeyEvent(0x45, 1); g_pauseTap = 1; }
static void EnhClose(const char* why)
{
    g_nameEdit = false;                             // v1.62: an open name box is cancelled
    if (g_enhDirty) { if (EnhSave()) g_enhDirty = false; }
    EnhStateSave();                                 // v0.56: tab, row, open sections
    g_enhOpen = false;
    if (g_kbAutoPaused) { g_kbAutoPaused = false; if (PausedInLevel() && !g_enhFromOptions) TapPauseKey(); }   // v1.153: back to the game
    if (g_showLayout) HideLayout();
    if (g_enhFromOptions) *(volatile int*)(0x74B938 + 0x60) = 3;   // v0.31.4: Extended Menu selected again
    g_enhFromOptions = false;
    EnhIgnoreHeld();
    Log("enhancements menu closed (%s)", why);
}
// v0.32.4: the game's menu sounds (handles in globals, played like its own menus: 0x461300 (sound, 0, -1, 1.0f)):
// 0x73D69C up, 0x73D6A0 down (list code 0x478EC1 / 0x478F38), 0x73D6AC / 0x73D6B0 value change (Game Settings),
// 0x73D6C0 select, 0x73D6BC back (Options screen 0x4870A2 / 0x48711D)
static void MenuSound(DWORD global)
{
    __try {
        int h = *(volatile int*)global;
        if (h != -1) ((void (__cdecl*)(int, int, int, float))0x461300)(h, 0, -1, 1.0f);
    } __except (1) {}
}
static void EnhUpdate()
{
    if (g_pauseTap) { GameKeyEvent(0x45, 0); g_pauseTap = 0; }   // v1.153
    if (g_devMenuPreview != -99 && g_devMenuPreview != -98) {   // v0.72 dev: show the Achievements tab while paused, no pad
        if (PausedInLevel()) { EcHookWindow(); if (!g_enhStateLoaded) EnhStateLoad(); }   // v1.13 / v1.16 (dev preview: keyboard filter, open sections)
        if (PausedInLevel() && g_devMenuPreview >= 300) { g_enhFromOptions = false; g_enhOpen = true; g_enhPage = (g_devMenuPreview - 300) % 10; g_achDetail = -2; g_enhSel = g_devMenuPreview >= 310 ? 6 : 3; }   // v1.03 dev: 300+page = that page
        else if (PausedInLevel()) { int v = g_devMenuPreview; g_enhFromOptions = v >= 100; if (v >= 100) v -= 200; g_enhOpen = true; g_enhPage = 7; g_achDetail = v == -3 ? -2 : v; g_enhSel = 2; }
        return;
    }
    static bool prev[P_COUNT];
    bool edge[P_COUNT];
    for (int i = 0; i < P_COUNT; ++i) { edge[i] = g_raw[i] && !prev[i]; prev[i] = g_raw[i]; }
    LONG kb[KB_N]; for (int i = 0; i < KB_N; ++i) kb[i] = InterlockedExchange(&g_kbPress[i], 0);   // v1.48
    PausePicBank(g_betaPausePic && PausedInLevel());   // v0.50.9
    if (!g_enhOpen) {
        static bool wasPlain = false;
        bool plain = g_pad && PlainPause();
        if (plain != wasPlain) { wasPlain = plain; if (plain) Log("pause screen: enhancements menu available (%s)", kPadNames[g_enhOpenBtn]); }
        if (plain && g_enhOpenBtn >= 0 && edge[g_enhOpenBtn]) { g_kbUsed = false; EnhOpen(); return; }
        // v1.48: keyboard key - on the plain pause screen of a level (like pause + Y; the game's Esc menu draws over
        // ours, there Options -> Extended Menu is the way), not in photo mode
        static bool kWas = false; bool k = false;
        if (g_menuKeyVk) {
            HWND fw = GetForegroundWindow(); DWORD pid = 0; if (fw) GetWindowThreadProcessId(fw, &pid);
            if (pid == GetCurrentProcessId()) k = (GetAsyncKeyState(g_menuKeyVk) & 0x8000) != 0;
        }
        if (k && !kWas && !g_photo && PlainPause()) {
            g_kbUsed = true; g_enhFromOptions = false; g_kbAutoPaused = false; EnhOpen(); Log("enhancements menu: opened with the keyboard key");
        } else if (k && !kWas && !g_photo && !g_kbOpenWait && (*(volatile BYTE*)0x759BDC & 1) && !*(volatile BYTE*)0x736109) {
            TapPauseKey(); g_kbOpenWait = GetTickCount() + 1500;          // v1.153: in play - pause first
            Log("enhancements menu: keyboard key in play - pausing the game");
        }
        if (g_kbOpenWait) {
            if (PlainPause()) { g_kbOpenWait = 0; g_kbUsed = true; g_enhFromOptions = false; g_kbAutoPaused = true; EnhOpen(); Log("enhancements menu: opened with the keyboard key (game paused for it)"); }
            else if ((LONG)(GetTickCount() - g_kbOpenWait) > 0) { g_kbOpenWait = 0; Log("enhancements menu: pause screen did not show - menu not opened"); }
        }
        kWas = k;
        return;
    }
    {   // v1.48: keyboard presses count as the pad's (both work)
        bool any = false;
        for (int i = 0; i < 4; ++i) if (kb[i]) { g_dirPulse[i] = true; any = true; }
        static const int padOf[KB_N] = { -1, -1, -1, -1, P_SOUTH, P_EAST, P_WEST, P_LB, P_RB, P_LT, P_RT };
        for (int i = KB_A; i < KB_N; ++i) if (kb[i]) { edge[padOf[i]] = true; any = true; }
        if (any) { g_kbUsed = true; g_mcUsed = false; }
        else {                                           // a pad press switches the button lines back to pad icons
            for (int i = 0; i < P_COUNT; ++i) if (edge[i]) g_kbUsed = g_mcUsed = false;
            for (int i = 0; i < 4; ++i) if (g_dirPulse[i]) g_kbUsed = g_mcUsed = false;
        }
    }
    if (!PausedInLevel() && !g_enhFromOptions) { EnhClose("game unpaused"); return; }
    if (g_nameEdit) { NameEditUpdate(edge, g_dirPulse); return; }       // v1.62: the name box takes all input
    static int vis[kEnhCount];
    int n = EnhVisible(g_enhPage, vis);
    {   // v1.151: mouse
        LONG dx = InterlockedExchange(&g_mcDx, 0), dy = InterlockedExchange(&g_mcDy, 0), wh = InterlockedExchange(&g_mcWheel, 0);
        LONG lc = InterlockedExchange(&g_mcLeft, 0), rc = InterlockedExchange(&g_mcRight, 0);
        if (g_menuMouse && (dx || dy || wh || lc || rc)) {
            float k = g_b5k > 0.1f ? g_b5k : 1.0f, ky = g_b5ky > 0.1f ? g_b5ky : 1.0f;
            g_mcX += dx * g_menuMouseSpeed / k; g_mcY += dy * g_menuMouseSpeed / ky;
            if (g_mcX < 0) g_mcX = 0; if (g_mcX > 1279) g_mcX = 1279;
            if (g_mcY < 0) g_mcY = 0; if (g_mcY > 799) g_mcY = 799;
            if (dx || dy) g_mcShow = true;
            g_mcUsed = true; g_kbUsed = false;
            int mx = (int)g_mcX, my = (int)g_mcY;
            if (rc) edge[P_EAST] = true;                 // right click = back / close
            bool plainList = g_mcLayoutOk && !g_showLayout && g_achDetail == -2;
            int hitRow = -1, hitPage = -1;
            if (plainList) {
                for (int i = 0; i < g_mcRowN; ++i)
                    if (mx >= g_mcRow[i].x0 && mx <= g_mcRow[i].x1 && my >= g_mcRow[i].y0 && my < g_mcRow[i].y1) hitRow = i;
                for (int i = 0; i < g_mcPageN; ++i)
                    if (mx >= g_mcPage[i].x0 && mx <= g_mcPage[i].x1 && my >= g_mcPage[i].y0 && my < g_mcPage[i].y1) hitPage = g_mcPage[i].p;
            }
            if (plainList && (dx || dy) && hitRow >= 0 && g_mcRow[hitRow].k != g_enhSel && g_mcRow[hitRow].k < n) {
                g_enhSel = g_mcRow[hitRow].k; MenuSound(0x73D6A0);   // hover
            }
            if (wh) { if (wh > 0) g_dirPulse[0] = true; else g_dirPulse[1] = true; }   // wheel up / down = row up / down
            if (lc) {
                if (!plainList) edge[P_SOUTH] = true;          // level page / layout picture: click = A
                else if (hitPage >= 0 && hitPage != g_enhPage) {
                    g_enhPage = hitPage; g_enhSel = 0; g_enhStatus[0] = 0; MenuSound(0x73D6A0);
                    n = EnhVisible(g_enhPage, vis);
                } else if (hitRow >= 0 && g_mcRow[hitRow].k < n) {
                    const McRow& r = g_mcRow[hitRow];
                    g_enhSel = r.k;
                    const EnhItem& it = kEnh[vis[r.k]];
                    if (it.kind != EK_HEADER && it.kind != EK_ACTION && r.vw > 0 && mx >= r.vx0 - 10)
                        g_dirPulse[mx < r.vx0 + r.vw / 2 ? 2 : 3] = true;   // value: left half <, right half >
                    else edge[P_SOUTH] = true;                 // label: like A (toggle / open / do it)
                }
            }
        }
    }
    if (g_showLayout) {                                  // v0.33: the layout picture takes the pad until closed
        if (edge[P_EAST] || edge[P_SOUTH] || edge[P_START] || edge[g_enhOpenBtn]) { HideLayout(); MenuSound(0x73D6BC); }
        return;
    }
    if (g_achDetail != -2) {                             // v0.72: achievements level page
        if (g_enhPage != 7 || edge[P_LB] || edge[P_RB] || edge[g_enhOpenBtn] || edge[P_START]) g_achDetail = -2;
        else {
            if (edge[P_EAST] || edge[P_SOUTH]) { g_achDetail = -2; MenuSound(0x73D6BC); return; }
            int ids[40]; int an = AchOfLevel(g_achDetail, ids, 40); int& k = g_achPick[AchRowOf(g_achDetail)];
            if (an > 0 && g_dirPulse[0]) { k = (k + an - 1) % an; MenuSound(0x73D69C); }
            if (an > 0 && g_dirPulse[1]) { k = (k + 1) % an; MenuSound(0x73D6A0); }
            if (g_dirPulse[2] || g_dirPulse[3]) {        // previous / next level (Whole game after Ryker's)
                int L = g_achDetail + (g_dirPulse[3] ? 1 : -1);
                if (L > 15) L = -1; if (L < -1) L = 15;
                g_achDetail = L; g_achPick[AchRowOf(L)] = 0;
                for (int s = 0; s < n; ++s) if (AchRowLevel(kEnh[vis[s]].label) == L) g_enhSel = s;
                MenuSound(g_dirPulse[3] ? 0x73D6B0 : 0x73D6AC);
            }
            return;
        }
    }
    if (edge[P_EAST] || edge[g_enhOpenBtn] || edge[P_START]) { MenuSound(0x73D6BC); EnhClose("button"); return; }
    int pc = EnhPagesVisible();
    if (!EnhPageShown(g_enhPage)) { g_enhPage = 0; g_enhSel = 0; n = EnhVisible(g_enhPage, vis); }
    if (edge[P_LB] || edge[P_RB]) {
        g_enhPage = EnhPageAt((EnhPagePos(g_enhPage) + (edge[P_RB] ? 1 : pc - 1)) % pc);   // v1.38: through the shown tabs
        MenuSound(edge[P_RB] ? 0x73D6A0 : 0x73D69C);
        g_enhSel = 0; g_enhStatus[0] = 0;
        n = EnhVisible(g_enhPage, vis);
    }
    if (n <= 0) return;
    if (g_enhSel >= n) g_enhSel = n - 1;
    // v0.56: section headings are selectable (A / right = open, left = close); LT / RT jump between sections
    if (g_dirPulse[0]) { g_enhSel = (g_enhSel + n - 1) % n; MenuSound(0x73D69C); }
    if (g_dirPulse[1]) { g_enhSel = (g_enhSel + 1) % n; MenuSound(0x73D6A0); }
    if (edge[P_LT] || edge[P_RT]) {
        int d = edge[P_RT] ? 1 : -1, k = g_enhSel;
        for (int step = 0; step < n; ++step) { k = (k + d + n) % n; if (kEnh[vis[k]].kind == EK_HEADER) break; }
        g_enhSel = k; MenuSound(d > 0 ? 0x73D6A0 : 0x73D69C);
    }
    if (kEnh[vis[g_enhSel]].kind == EK_HEADER) {
        int h = vis[g_enhSel]; bool want = g_secOpen[h];
        if (edge[P_SOUTH]) want = !want;
        if (g_dirPulse[3]) want = true;
        if (g_dirPulse[2]) want = false;
        if (want != g_secOpen[h]) { g_secOpen[h] = want; MenuSound(0x73D6C0); }
        if (edge[P_WEST]) EnhStatus("Highlight a setting to reset it");   // v1.00: no reset-all on a heading
        return;
    }
    const EnhItem& it = kEnh[vis[g_enhSel]];
    // v0.20.2: holding left/right for more than 1.5 s changes 5 steps at a time
    static DWORD holdStart = 0;
    if (g_dirDown[2] || g_dirDown[3]) { if (!holdStart) holdStart = GetTickCount(); } else holdStart = 0;
    int mult = (holdStart && GetTickCount() - holdStart > 1500) ? 5 : 1;
    if (it.kind == EK_FLOAT && it.step < 0.05f && holdStart) {        // v0.29: fine 0.01 steps speed up more
        DWORD held = GetTickCount() - holdStart;
        mult = held > 3000 ? 25 : held > 1500 ? 10 : held > 600 ? 3 : 1;
    }
    if (it.kind == EK_ACTION && AchRowLevel(it.label) != -2 && edge[P_SOUTH]) {   // v0.72: open the level page
        g_achDetail = AchRowLevel(it.label); g_achPick[AchRowOf(g_achDetail)] = 0; MenuSound(0x73D6C0); return;
    }
    if (g_dirPulse[2] && it.kind != EK_ACTION) { EnhChange(it, -1, mult); MenuSound(0x73D6AC); }
    if (g_dirPulse[3] && it.kind != EK_ACTION) { EnhChange(it, +1, mult); MenuSound(0x73D6B0); }
    if (edge[P_SOUTH]) { EnhChange(it, +1); MenuSound(0x73D6C0); }
    if (edge[P_WEST] && it.kind != EK_ACTION) { EnhResetOne(it); MenuSound(0x73D6C0); }   // v1.00: this setting only
}

// ---- drawing
static int  g_drawFont = -1;
static DWORD g_drawSx = 0, g_drawSy = 0;
static void EnhText(int x, int y, const char* s, DWORD rgb)
{
    *(volatile DWORD*)0x91327C = (rgb & 0x00FFFFFF) | 0xFF000000;    // r, g, b, a (byte order)
    ((DrawText_t)0x5186B0)(x, y, s, g_drawFont, g_drawSx, g_drawSy);
    // v0.31.6: pad icons are coloured pictures in the font, tinted by the text colour - on the paper (dark text)
    // they would turn black. Draw each icon again in white (= its own colours) on top, at the x where the game's
    // text measure 0x5185E0 (w, h, text, length, font) says it starts.
    if ((rgb & 0x00FFFFFF) == 0xFFFFFF || !g_enhFromOptions || !s) return;
    for (int i = 0; s[i]; ++i) {
        if (!IsIconChar((BYTE)s[i])) continue;
        int w = 0, h = 0;
        if (i > 0) ((void (__cdecl*)(int*, int*, const char*, int, int))0x5185E0)(&w, &h, s, i, g_drawFont);
        char one[2] = { s[i], 0 };
        *(volatile DWORD*)0x91327C = 0xFFFFFFFF;
        ((DrawText_t)0x5186B0)(x + w, y, one, g_drawFont, g_drawSx, g_drawSy);
    }
    *(volatile DWORD*)0x91327C = (rgb & 0x00FFFFFF) | 0xFF000000;
}
static const char* EnhBtn(int i)      // a pad button as an icon (or its name)
{
    int style = PromptStyleNow();
    if (style != ST_KEYBOARD) {
        const BYTE* icons = style == ST_PLAYSTATION ? kIconPS : style == ST_DECK ? kIconDeck : kIconXbox;
        bool dpad = i >= P_DUP && i <= P_DRIGHT;
        if (icons[i] && (!dpad || g_drawFont >= 0)) return g_iconStr[icons[i]];   // hud font has no D-pad icons
    }
    return kPadNames[i];
}
// ---- v0.32: the menu opened from the game's Options, drawn like the game's own option screens:
// rows 20 px apart from x 60, the game's black brush bar behind the selected row (white text), values between the
// game's arrows (misc_arrow.tga), "A / B" hints top right. Game draw calls (as its list code 0x48C3E0 uses them):
//   colour 0x510B60 (r, g, b, a); sprite 0x510C80 (tex, x, y, scale x, scale y); stretched sprite 0x510C20
//   (tex, x, y, w, h, u0, v0, u1, v1, mirror, 0, scale x, scale y, 0); texture 0x50C750 (name, -1);
//   texture size 0x50BEB0 (tex, &w, &h); text size 0x5185E0 (&w, &h, text, count, font).
//   Selection bar: left part tex [0x620B40] at text x - [0x620B44], rest tex [0x620B48] at text x, tinted black.
static int PaperTextW(const char* s)
{
    int w = 0, h = 0;
    ((void (__cdecl*)(int*, int*, const char*, int, int))0x5185E0)(&w, &h, s, -1, g_drawFont);
    return w;
}
// v0.61: help line wrapped at spaces to maxW (tester: "Gunfire head gibs" help ran off the screen). Up to 3 lines;
// returns how many lines it used.
static int EnhHelpWrapped(int x, int y, int maxW, int lh, const char* s, DWORD rgb)
{
    if (!s || !*s) return 1;
    char buf[200];
    int lines = 0;
    while (*s && lines < 3) {
        int n = (int)strlen(s), cut = n;
        if (lines < 2) {
            while (cut > 0) {
                int w = 0, h = 0;
                ((void (__cdecl*)(int*, int*, const char*, int, int))0x5185E0)(&w, &h, s, cut, g_drawFont);
                if (w <= maxW) break;
                int sp = cut - 1;
                while (sp > 0 && s[sp] != ' ') --sp;
                if (sp <= 0) break;   // one long word: draw it whole
                cut = sp;
            }
        }
        if (cut <= 0) cut = n;
        if (cut > (int)sizeof(buf) - 1) cut = sizeof(buf) - 1;
        memcpy(buf, s, cut); buf[cut] = 0;
        EnhText(x, y + lines * lh, buf, rgb);
        ++lines;
        s += cut;
        while (*s == ' ') ++s;
    }
    return lines ? lines : 1;
}
static void PaperColor(int r, int g, int b, int a) { ((void (__cdecl*)(int, int, int, int))0x510B60)(r, g, b, a); }
static void PaperSprite(int tex, int x, int y)
{
    ((void (__cdecl*)(int, int, int, DWORD, DWORD))0x510C80)(tex, x, y, *(DWORD*)0x6766D4, *(DWORD*)0x6766D8);
}
static void PaperStretch(int tex, int x, int y, int w, int h, int u0, int v0, int u1, int v1)
{
    ((void (__cdecl*)(int, int, int, int, int, int, int, int, int, int, int, DWORD, DWORD, int))0x510C20)
        (tex, x, y, w, h, u0, v0, u1, v1, 0, 0, *(DWORD*)0x6766D4, *(DWORD*)0x6766D8, 0);
}
// v0.32.1: the bar = left end [0x620B40] (width [0x620B44]) + middle [0x620B3C] stretched to the text + right end
// [0x620B48] (v0.32 drew only the two ends)
static void PaperBar(int textX, int textY, int fh, int textW)
{
    int a = *(volatile int*)0x620B40, m = *(volatile int*)0x620B3C, e = *(volatile int*)0x620B48;
    int off = *(volatile int*)0x620B44;
    int aw = 0, ah = 0, mw = 0, mh = 0, ew = 0, eh = 0;
    if (a >= 0) ((void (__cdecl*)(int, int*, int*))0x50BEB0)(a, &aw, &ah);
    if (m >= 0) ((void (__cdecl*)(int, int*, int*))0x50BEB0)(m, &mw, &mh);
    if (e >= 0) ((void (__cdecl*)(int, int*, int*))0x50BEB0)(e, &ew, &eh);
    static bool logged = false;
    if (!logged) { logged = true; Log("options: bar parts %d (%dx%d) %d (%dx%d) %d (%dx%d), left width %d", a, aw, ah, m, mw, mh, e, ew, eh, off); }
    int h = mh > 0 ? mh : ah;
    int y = textY + (fh - h) / 2;
    PaperColor(0, 0, 0, 255);
    if (a >= 0) PaperSprite(a, textX - off, textY + (fh - ah) / 2);
    if (m >= 0 && mw > 0 && textW > 0) PaperStretch(m, textX, y, textW, mh, 0, 0, mw, mh);
    if (e >= 0) PaperSprite(e, textX + textW, textY + (fh - eh) / 2);
}
// v1.38: the notebook copied into mini.vpp always_loaded.ceg by the menuart part (ec_menu_paper.tga = the player's
// misc.vpp int-mainmenu options_bg.tga) - a level does not load the main menu's own copy. Looked up every frame
// (like B5Ready: no slot is created for a missing name).
static int PaperArt(int* w, int* h)
{
    int t = -1; *w = *h = 0;
    __try { t = ((int (__cdecl*)(const char*))0x50BE30)("ec_menu_paper.tga"); } __except (1) { t = -1; }
    if (t >= 0) __try { ((void (__cdecl*)(int, int*, int*))0x50BEB0)(t, w, h); } __except (1) { t = -1; }
    if (t < 0 || *w < 128 || *h < 128) t = -1;
    static int logged = -2;
    if (logged != (t >= 0)) { logged = t >= 0; Log("menu: paper %s", t >= 0 ? "found (ec_menu_paper.tga)" : "not installed in mini.vpp - the in-level menu uses the text look"); }
    return t;
}
// v1.38 / v1.39 (user: the game's in-game menu -> Options -> Extended Menu = the paper like the main menu; pause + Y =
// the dark B5 menu): opened from Options in a level (any Layout), or pause + Y with Layout 0, and the paper installed
// = the paper menu, drawn at the end of the frame like B5 (over the HUD and the game's pause text)
static bool PaperLate()
{
    if (!g_enhOpen || g_showLayout || !PausedInLevel() || !(g_enhFromOptions || g_enhLayout == 0)) return false;
    int w, h; return PaperArt(&w, &h) >= 0;
}
// v0.32.1: in the pause menu, the main menu's full-screen notebook (options_bg.tga) below the title bar
static void PaperNotebook(int W, int H, bool ownBar = false)
{
    {   // v1.38
        int aw, ah, a = PaperArt(&aw, &ah);
        if (a >= 0) {
            int top = H * 66 / 800;
            PaperColor(255, 255, 255, 255);
            PaperStretch(a, 0, top, W, H - top - 6, 0, ah * (top + 6) / H, aw, ah);
            if (ownBar) {                                // pause + Y: no game title bar - the same dark bar, our title
                PaperColor(26, 26, 26, 255);
                PaperStretch(a, 0, 0, W, top, 0, ah / 2, aw, ah / 2 + 1);
                EnhText(W * 60 / 1280, H * 22 / 800, "EXTENDED MENU", 0xFFFFFF);
            } else {
                PaperColor(44, 44, 44, 255);
                PaperStretch(a, 0, 0, W, 4, 0, ah / 2, aw, ah / 2 + 1);
            }
            return;
        }
    }
    static int tex = -2, tw = 0, th = 0;
    if (tex == -2) {
        tex = ((int (__cdecl*)(const char*, int))0x50C750)("options_bg.tga", -1);
        if (tex >= 0) ((void (__cdecl*)(int, int*, int*))0x50BEB0)(tex, &tw, &th);
        Log("options: notebook texture %d (%dx%d)", tex, tw, th);
    }
    if (tex < 0 || tw <= 0 || th <= 0) return;
    // v1.02 (GitHub #1 log: "notebook texture 1858 (32x32)"): in a level options_bg.tga is NOT loaded - the lookup
    // gives the game's 32x32 stand-in, stretched full screen under the menu. Skip it (the B5 layout is used there now).
    if (tw < 128 || th < 128) return;
    int top = H * 66 / 800;                          // the game's title bar stays visible above it
    PaperColor(255, 255, 255, 255);
    // v0.32.9: ending exactly on the last screen row put a half-bright line on screen row 0 - stop 2 px short
    PaperStretch(tex, 0, top, W, H - top - 6, 0, th * (top + 6) / H, tw, th);
    // v0.32.10: a faint light line stayed on screen row 0 - paint the top rows in the title bar's dark grey
    // (the notebook texture tinted down to about 26 / 255, like the bar) after the notebook
    PaperColor(44, 44, 44, 255);
    PaperStretch(tex, 0, 0, W, 4, 0, th / 2, tw, th / 2 + 1);
}
static void PaperArrow(int x, int y, bool left)
{
    static int tex = -2, tw = 0, th = 0;
    if (tex == -2) {
        tex = ((int (__cdecl*)(const char*, int))0x50C750)("misc_arrow.tga", -1);
        if (tex >= 0) ((void (__cdecl*)(int, int*, int*))0x50BEB0)(tex, &tw, &th);
        Log("options: arrow texture %d (%dx%d), bar textures %d %d offset %d", tex, tw, th,
            *(volatile int*)0x620B40, *(volatile int*)0x620B48, *(volatile int*)0x620B44);
    }
    if (tex < 0 || tw <= 0) return;
    PaperColor(0, 0, 0, 255);
    ((void (__cdecl*)(int, int, int, int, int, int, int, int, int, int, int, DWORD, DWORD, int))0x510C20)
        (tex, x, y, 16, 16, 0, 0, tw, th, left ? 1 : 0, 0, *(DWORD*)0x6766D4, *(DWORD*)0x6766D8, 0);
}
// v0.32.4: like the game's lists, the selected row's text pulses between white and red (200, 20, 20)
static DWORD PaperPulse()
{
    float t = (float)(GetTickCount() % 3000) / 3000.0f;   // v0.32.8: 3 s per pulse (user choice)
    float f = 0.5f - 0.5f * cosf(t * 6.2831853f);
    int r = (int)(255 + (200 - 255) * f), g = (int)(250 + (20 - 250) * f), b = (int)(250 + (20 - 250) * f);
    return (DWORD)((b << 16) | (g << 8) | r);
}
// v0.72: achievements level page - title, "n of m unlocked", one row per achievement (status | points | title), the
// picked one's description below, button hints at the bottom.
static int EnhHelpWrapped(int x, int y, int w, int lh, const char* s, DWORD rgb);
static void AchDrawLevelPage(int x0, int y, int W, int H, int fh, int lh, int cw, DWORD kInk, DWORD kSoft, DWORD kFaint, bool paper = true, DWORD kPick = 0)
{
    char line[200];
    int L = g_achDetail, ids[40]; int an = AchOfLevel(L, ids, 40), got = 0;
    for (int k = 0; k < an; ++k) if (g_achGot[ids[k]]) ++got;
    int& pick = g_achPick[AchRowOf(L)]; if (pick < 0 || pick >= an) pick = 0;
    snprintf(line, sizeof(line), "%s  -  %d of %d unlocked", L < 0 ? "Whole game" : kAchLevelNames[L], got, an);
    EnhText(x0, y, line, kInk);
    y += lh + lh / 2;
    int xs = x0 + cw, xp = xs + PaperTextW("NOT YET") + cw * 3, xt = xp + PaperTextW("00 pts") + cw * 2;
    int rows = (int)((H * 0.62f - y) / lh); if (rows < 4) rows = 4;
    int first = 0; if (an > rows) { first = pick - rows / 2; if (first < 0) first = 0; if (first > an - rows) first = an - rows; }
    if (first > 0) EnhText(xs, y - lh / 2 - lh / 2, "...", kFaint);
    for (int k = first; k < an && k < first + rows; ++k) {
        const AchDef& a = kAch[ids[k]]; bool g = g_achGot[ids[k]];
        DWORD col = k == pick ? (paper ? PaperPulse() : kPick) : g ? kInk : kFaint;
        EnhText(xs, y, g ? "GOT IT" : "NOT YET", col);
        snprintf(line, sizeof(line), "%d pt%s", a.points, a.points == 1 ? "" : "s"); EnhText(xp, y, line, col);
        if (k == pick && paper) PaperBar(xt, y, fh, PaperTextW(a.title));
        if (k == pick && !paper) EnhText(xs - cw * 2, y, ">", kPick);
        EnhText(xt, y, a.title, col);
        y += lh;
    }
    if (first + rows < an) EnhText(xs, y, "...", kFaint);
    y += lh;
    if (an > 0) {
        const AchDef& a = kAch[ids[pick]];
        const char* d = a.desc;                          // "Crackhouse: Perform ..." -> "Perform ..." (the title says the level)
        if (L >= 0) { size_t ln = strlen(kAchLevelNames[L]); if (!strncmp(d, kAchLevelNames[L], ln) && d[ln] == ':') { d += ln + 1; while (*d == ' ') ++d; } }
        snprintf(line, sizeof(line), "%s%s", d,
                 g_achGot[ids[pick]] ? "" : AchTracked(a) ? "" : "   (the plugin cannot detect this one yet)");
        y += (EnhHelpWrapped(x0, y, W - 2 * x0, lh, line, kInk) - 1) * lh;
    }
    y += lh * 2;
    if (g_kbUsed) snprintf(line, sizeof(line), "Up Down  Choose      Left Right  Other level      Esc  Back to the list");   // v1.48
    else snprintf(line, sizeof(line), "%s %s  Choose      %s %s  Other level      %s  Back to the list",
             EnhBtn(P_DUP), EnhBtn(P_DDOWN), EnhBtn(P_DLEFT), EnhBtn(P_DRIGHT), EnhBtn(P_EAST));
    EnhText(x0, y, line, kSoft);
}
static void EnhDrawPaper(int W, int H, int fh)
{
    g_b5k = W / 1280.0f; g_b5ky = H / 800.0f;            // v1.152: mouse in the paper menu too (design coordinates)
    g_mcRowN = 0; g_mcPageN = 0; g_mcLayoutOk = true;
    const float mkx = 1280.0f / W, mky = 800.0f / H;
    auto McRowPx = [&](int k, int x0, int y0, int x1, int y1, int vx0 = 0, int vw = 0) {
        McAddRow(k, (int)(x0 * mkx), (int)(y0 * mky), (int)(x1 * mkx), (int)(y1 * mky), (int)(vx0 * mkx), (int)(vw * mkx)); };
    auto McTabPx = [&](int p, int x0, int y0, int x1, int y1) {
        McAddTab(p, (int)(x0 * mkx), (int)(y0 * mky), (int)(x1 * mkx), (int)(y1 * mky)); };
    const DWORD kInk = 0x000000, kOnBar = 0xFFFFFF, kSoft = 0x282828, kFaint = 0x3C3C3C;   // v0.32.2: darker
    char line[160];
    int cw = (int)(fh * g_enhCharW + 0.5f); if (cw < 4) cw = 4;
    int lh = H * 20 / 800; if (lh < fh + 2) lh = fh + 2;
    int x0 = W * 60 / 1280, y = H * 104 / 800;
    if (PausedInLevel()) PaperNotebook(W, H, !g_enhFromOptions);   // v0.32.1: same notebook as the main menu (v1.38: own bar for pause + Y)
    // top right, where the game shows its own "A Select / B Back"
    int xr = W - W * 122 / 1280, yr = H * 30 / 800;
    const DWORD kHint = 0xC8EBC8;   // v0.32.5: the game's pale green hint colour, one space after the icon
    snprintf(line, sizeof(line), "%s Change", g_kbUsed ? "Enter" : EnhBtn(P_SOUTH)); EnhText(xr, yr, line, kHint);
    snprintf(line, sizeof(line), "%s Back", g_kbUsed ? "Esc" : EnhBtn(P_EAST));    EnhText(xr, yr + H * 20 / 800, line, kHint);
    // page tabs: the current page sits on the brush bar
    int x = x0;
    int tabsW = 0;   // v0.52: 8 pages - if all tabs do not fit, show previous / current / next + "page n/8"
    const int pcV = EnhPagesVisible();
    for (int i = 0; i < pcV; ++i) tabsW += PaperTextW(kEnhPages[EnhPageAt(i)]) + cw * 3;
    if (x0 + tabsW < W - x0) {
        for (int i = 0; i < pcV; ++i) { int p = EnhPageAt(i);
            McTabPx(p, x - cw, y - lh / 3, x + PaperTextW(kEnhPages[p]) + cw, y + fh + lh / 3);   // v1.152
            if (p == g_enhPage) PaperBar(x, y, fh, PaperTextW(kEnhPages[p]));
            EnhText(x, y, kEnhPages[p], p == g_enhPage ? kOnBar : kFaint);
            x += PaperTextW(kEnhPages[p]) + cw * 3;
        }
    } else {
        int cp = EnhPagePos(g_enhPage), pv = EnhPageAt((cp + pcV - 1) % pcV), nx = EnhPageAt((cp + 1) % pcV);
        char t[64];
        snprintf(t, sizeof(t), "< %s", kEnhPages[pv]); McTabPx(pv, x - cw, y - lh / 3, x + PaperTextW(t) + cw, y + fh + lh / 3);
        EnhText(x, y, t, kFaint); x += PaperTextW(t) + cw * 3;
        PaperBar(x, y, fh, PaperTextW(kEnhPages[g_enhPage])); EnhText(x, y, kEnhPages[g_enhPage], kOnBar);
        x += PaperTextW(kEnhPages[g_enhPage]) + cw * 3;
        snprintf(t, sizeof(t), "%s >", kEnhPages[nx]); McTabPx(nx, x - cw, y - lh / 3, x + PaperTextW(t) + cw, y + fh + lh / 3);
        EnhText(x, y, t, kFaint); x += PaperTextW(t) + cw * 3;
        snprintf(t, sizeof(t), "(page %d/%d)", cp + 1, pcV); EnhText(x, y, t, kFaint);
    }
    y += lh * 2;
    if (g_achDetail != -2 && g_enhPage == 7) { AchDrawLevelPage(x0, y, W, H, fh, lh, cw, kInk, kSoft, kFaint); B5Cursor(); return; }   // v0.72
    static int vis[kEnhCount];
    int n = EnhVisible(g_enhPage, vis);
    // label and value columns sized from this page
    int labelW = 0, valW = 0;
    for (int k = 0; k < n; ++k) {
        const EnhItem& it = kEnh[vis[k]];
        if (it.kind == EK_HEADER) continue;
        if (it.pad >= 0) snprintf(line, sizeof(line), "%s  %s", EnhBtn(it.pad), it.label); else snprintf(line, sizeof(line), "%s", it.label);
        int w = PaperTextW(line); if (w > labelW) labelW = w;
        char v[48]; EnhValueText(it, v, sizeof(v)); w = PaperTextW(v); if (w > valW) valW = w;
    }
    int xl = x0 + cw, xv = xl + labelW + cw * 4, colW = valW + 16 * 2 + cw * 4;
    // scrolling for long pages
    static int scroll = 0, scrollPage = -1;
    if (scrollPage != g_enhPage) { scroll = 0; scrollPage = g_enhPage; }
    int rows = (int)((H * 0.84f - y - lh * 3) / lh); if (rows < 5) rows = 5;
    if (n <= rows) scroll = 0;
    else {
        int want = g_enhSel; if (want > 0 && false) --want;
        if (want < scroll) scroll = want;
        if (g_enhSel >= scroll + rows) scroll = g_enhSel - rows + 1;
        if (scroll > n - rows) scroll = n - rows;
        if (scroll < 0) scroll = 0;
    }
    if (scroll > 0) EnhText(xl, y - lh, "...", kFaint);
    for (int k = scroll; k < n && k < scroll + rows; ++k) {
        const EnhItem& it = kEnh[vis[k]];
        bool sel = k == g_enhSel;
        if (it.kind == EK_HEADER) {                    // v0.56: folding section heading
            int hi = vis[k];
            if (g_secOpen[hi]) snprintf(line, sizeof(line), "-  %s", it.label);
            else snprintf(line, sizeof(line), "+  %s   (%d)", it.label, EnhSectionSize(hi));
            McRowPx(k, x0 - cw, y - (lh - fh) / 2, xv + colW + cw, y - (lh - fh) / 2 + lh);   // v1.152
            if (sel) PaperBar(x0, y, fh, PaperTextW(line));
            EnhText(x0, y, line, sel ? PaperPulse() : kSoft); y += lh; continue;
        }
        const char* need = EnhNeeds(it);
        if (it.pad >= 0) snprintf(line, sizeof(line), "%s  %s", EnhBtn(it.pad), it.label); else snprintf(line, sizeof(line), "%s", it.label);
        if (it.kind == EK_ACTION) McRowPx(k, x0 - cw, y - (lh - fh) / 2, xv + colW + cw, y - (lh - fh) / 2 + lh);   // v1.152
        else McRowPx(k, x0 - cw, y - (lh - fh) / 2, xv + colW + cw, y - (lh - fh) / 2 + lh, xv, colW);
        if (sel) PaperBar(xl, y, fh, PaperTextW(line));
        EnhText(xl, y, line, sel ? PaperPulse() : need ? kFaint : kInk);
        if (it.kind == EK_ACTION) {
            if (g_enhPage == 7 && it.label == g_achRowLabel[0]) {}       // v0.70: total row - nothing to "do"
            else if (sel && AchRowLevel(it.label) != -2) { snprintf(line, sizeof(line), "%s  Open", EnhBtn(P_SOUTH)); EnhText(xv, y, line, kInk); }
            else if (sel) { snprintf(line, sizeof(line), "%s  Confirm", EnhBtn(P_SOUTH)); EnhText(xv, y, line, kInk); }
        } else {
            char v[48]; EnhValueText(it, v, sizeof(v));
            int ay = y + (fh - 16) / 2;
            PaperArrow(xv, ay, true);
            EnhText(xv + (colW - PaperTextW(v)) / 2, y, v, need ? kFaint : kInk);
            PaperArrow(xv + colW - 16, ay, false);
        }
        y += lh;
    }
    if (scroll + rows < n) EnhText(xl, y, "...", kFaint);
    y += lh;
    // help for the selected row
    if (g_enhSel < n) {
        const EnhItem& it = kEnh[vis[g_enhSel]];
        const char* help = it.help;
        char hb[120];
        if (it.kind == EK_HEADER) help = g_secOpen[vis[g_enhSel]] ? (g_kbUsed ? "Enter or left: close this section" : "A or left: close this section") : (g_kbUsed ? "Enter or right: open this section" : "A or right: open this section");
        if (it.kind == EK_ACTION && AchRowLevel(it.label) != -2) help = "Press A to see every achievement of this level";   // v0.72
        if (const char* nd = (it.kind == EK_HEADER) ? nullptr : EnhNeeds(it)) help = nd;
        if (it.kind == EK_BIND || it.kind == EK_BIND_HOSTAGE) {
            int a = ActionOf(*(Target*)it.ptr);
            if (a < 0)                                     BindIniHelp(*(Target*)it.ptr, hb, (int)sizeof(hb));
            else if (a == 0 && it.kind == EK_BIND_HOSTAGE) snprintf(hb, sizeof(hb), "While holding a shield this button does its normal action");
            else if (a == 0)                               snprintf(hb, sizeof(hb), "This button does nothing");
            else snprintf(hb, sizeof(hb), "Sends %s%s", kActions[a].keyName,
                          it.pad == P_BACK && kActions[a].t.value != VK_ESCAPE ? " - keep In-game menu on a button" : "");
            help = hb;
        }
        if (help) y += (EnhHelpWrapped(x0, y, W - 2 * x0, lh, help, kInk) - 1) * lh;
    }
    y += lh * 2;
    if (g_mcUsed) snprintf(line, sizeof(line), "Click  Select      Click the arrows  Change      Wheel  Move      Right-click  Back");   // v1.152
    else if (g_kbUsed) snprintf(line, sizeof(line), "Q E  Tab      Tab  Section      R  Default");   // v1.48
    else snprintf(line, sizeof(line), "%s %s  Tab      %s %s  Section      %s  Default", EnhBtn(P_LB), EnhBtn(P_RB), EnhBtn(P_LT), EnhBtn(P_RT), EnhBtn(P_WEST));
    EnhText(x0, y, line, kInk);
    if (g_enhStatus[0] && GetTickCount() - g_enhStatusAt < 3000) EnhText(x0, y + lh, g_enhStatus, kInk);
    B5Cursor();   // v1.152
}
// v0.33: draws pause_controller.tga centred at 4:3 over black; logs once whether the game has the picture loaded
static void EnhLayout(int W, int H, int fh, bool backHint = true)
{
    static int tw = 0, th = 0, texFor = -1;
    int& tex = g_layoutTex;
    int want = (!backHint && g_betaPausePic == 2) ? 2 : 1;   // v0.50.10: 2 = PS2 picture (pause screen only)
    if (texFor != want) { tex = -2; texFor = want; }
    if (tex == -2) {
        // v0.50.10: PS2 = pause_controller_ps2.tga (added to misc.vpp int-pause.ceg by build_pause_ps2.py); missing
        // (a stand-in or a small texture) -> the retail Xbox picture
        if (want == 2) {
            tex = ((int (__cdecl*)(const char*, int))0x50C750)("pause_ctrl_ps2.tga", -1);   // v0.54.2: was pause_controller_ps2.tga (24 chars = crash when the bank loads)
            tw = th = 0;
            if (tex >= 0) ((void (__cdecl*)(int, int*, int*))0x50BEB0)(tex, &tw, &th);
            Log("layout: pause_ctrl_ps2.tga texture %d (%dx%d)%s", tex, tw, th, (tex < 0 || tw < 256) ? " - not installed, Xbox picture used" : "");
            if (tex < 0 || tw < 256) tex = -2; else goto have;
        }
        tex = ((int (__cdecl*)(const char*, int))0x50C750)("pause_controller.tga", -1);
        if (tex >= 0) ((void (__cdecl*)(int, int*, int*))0x50BEB0)(tex, &tw, &th);
        Log("layout: pause_controller.tga texture %d (%dx%d)", tex, tw, th);
    have:;
    }
    if (tex < 0 || tw <= 0 || th <= 0) {
        EnhText(W / 10, H / 2, "The game has not loaded the controller picture here - see ExtendedCut.log", 0xFFFFFF);
        return;
    }
    PaperColor(0, 0, 0, 255);
    PaperStretch(tex, 0, 0, W, H, 0, 0, tw, th);          // black backdrop (texture tinted black)
    int w = H * 4 / 3; if (w > W) w = W;
    int h = w * 3 / 4;
    PaperColor(255, 255, 255, 255);
    PaperStretch(tex, (W - w) / 2, (H - h) / 2, w, h, 0, 0, tw, th);
    if (!backHint) return;
    char line[80]; snprintf(line, sizeof(line), "%s Back", g_kbUsed ? "Esc" : EnhBtn(P_EAST));
    EnhText(W - W * 122 / 1280, H * 30 / 800, line, 0xC8EBC8);
}
// ---------------------------------------------------------------- v1.01: Extended menu layout "B5" (user's pick, Nov 20)
// Dark sidebar with the pages + the game's faded skull, torn edge, settings over the dimmed paused game, the game's
// white brush bar on the selected row, help in its own box, button line right of the sidebar. Art from the player's
// own files, added to mini.vpp always_loaded.ceg by the installer part "menuart" (ec_menuart.py): ec_menu_skull /
// _edge / _splat / _bar. Missing -> the old text layout. Designed at 1280 x 800, scaled to the window.
int g_enhLayout = 1;                     // [Enhancements] Layout: 1 = B5 for pause + Y, 0 = the paper / text layout there too
struct B5Tex { const char* name; int tex, w, h; };
static B5Tex g_b5[4] = { { "ec_menu_skull.tga", -2 }, { "ec_menu_edge.tga", -2 }, { "ec_menu_splat.tga", -2 }, { "ec_menu_bar.tga", -2 } };
static bool B5Ready()
{
    bool ok = true;
    for (auto& t : g_b5) {
        __try { t.tex = ((int (__cdecl*)(const char*))0x50BE30)(t.name); } __except (1) { t.tex = -1; }
        t.w = t.h = 0;
        if (t.tex >= 0) __try { ((void (__cdecl*)(int, int*, int*))0x50BEB0)(t.tex, &t.w, &t.h); } __except (1) { t.tex = -1; }
        if (t.tex < 0 || t.w <= 0) ok = false;
    }
    static int logged = -1;
    if (logged != (int)ok) { logged = ok; Log("menu: B5 layout %s", ok ? "art found" : "art not installed (mini.vpp) - old layout"); }
    return ok;
}
static int B5X(int x) { return (int)(x * g_b5k + 0.5f); }
static int B5Y(int y) { return (int)(y * g_b5ky + 0.5f); }
static void B5Fill(int x, int y, int w, int h, int r, int g, int b, int a)      // solid: the middle of the white bar
{
    const B5Tex& t = g_b5[3];
    PaperColor(r, g, b, a);
    PaperStretch(t.tex, B5X(x), B5Y(y), B5X(w), B5Y(h), t.w * 3 / 8, t.h / 4, t.w * 5 / 8, t.h * 3 / 4);
}
static void B5Pic(int i, int x, int y, int w, int h, int r, int g, int b, int a)
{
    const B5Tex& t = g_b5[i];
    PaperColor(r, g, b, a);
    PaperStretch(t.tex, B5X(x), B5Y(y), B5X(w), B5Y(h), 0, 0, t.w, t.h);
}
static int B5TextW(const char* s, int font, float k)
{
    int w = 0, h = 0;
    __try { ((void (__cdecl*)(int*, int*, const char*, int, int))0x5185E0)(&w, &h, s, -1, font); } __except (1) { w = 0; }
    return (int)(w * k);
}
// text at design coordinates, k = size in "design pixels" per font pixel
static void B5Text(int x, int y, const char* s, DWORD rgb, float k, int font)
{
    *(volatile DWORD*)0x91327C = (rgb & 0x00FFFFFF) | 0xFF000000;
    float kk = k * g_b5ky;
    ((TextK_t)0x518800)(B5X(x), B5Y(y), FBits(kk), FBits(kk), s, font, g_drawSx, g_drawSy);
}
static void B5Upper(char* d, const char* s, size_t n) { size_t i = 0; for (; s[i] && i < n - 1; ++i) d[i] = (char)toupper((unsigned char)s[i]); d[i] = 0; }
static int B5Wrap(int x, int y, int maxW, int lh, const char* s, DWORD rgb, float k, int font, int maxLines, bool draw = true)
{
    char buf[200]; int lines = 0;
    while (s && *s && lines < maxLines) {
        int n = (int)strlen(s), cut = n;
        if (cut > 199) cut = 199;
        while (cut > 0) {
            char t[200]; memcpy(t, s, cut); t[cut] = 0;
            if (B5TextW(t, font, k) <= maxW) break;
            int sp = cut - 1; while (sp > 0 && s[sp] != ' ') --sp;
            if (sp <= 0) break;
            cut = sp;
        }
        if (cut <= 0) cut = n > 199 ? 199 : n;
        memcpy(buf, s, cut); buf[cut] = 0;
        if (draw) B5Text(x, y + lines * lh, buf, rgb, k, font);
        ++lines; s += cut; while (*s == ' ') ++s;
    }
    return lines;
}
static const char* EnhHelpOf(int idx, char* hb, size_t n)
{
    const EnhItem& it = kEnh[idx];
    const char* help = it.help;
    if (it.kind == EK_HEADER) help = g_secOpen[idx] ? (g_kbUsed ? "Enter or left: close this section" : "A or left: close this section") : (g_kbUsed ? "Enter or right: open this section" : "A or right: open this section");
    if (it.kind == EK_ACTION && AchRowLevel(it.label) != -2) help = "Press A to see every achievement of this level";
    if (const char* nd = (it.kind == EK_HEADER) ? nullptr : EnhNeeds(it)) help = nd;
    if (it.kind == EK_BIND || it.kind == EK_BIND_HOSTAGE) {
        int a = ActionOf(*(Target*)it.ptr);
        if (a < 0)                                     BindIniHelp(*(Target*)it.ptr, hb, (int)n);
        else if (a == 0 && it.kind == EK_BIND_HOSTAGE) snprintf(hb, n, "While holding a shield this button does its normal action");
        else if (a == 0)                               snprintf(hb, n, "This button does nothing");
        else snprintf(hb, n, "Sends %s%s", kActions[a].keyName, it.pad == P_BACK && kActions[a].t.value != VK_ESCAPE ? " - keep In-game menu on a button" : "");
        help = hb;
    }
    return help;
}
// v1.62: the kit name box (over every menu layout): name + on-screen keyboard + hints
static void NameEditDraw()
{
    RECT rc = {}; HWND w = GetActiveWindow(); if (!w) w = GetForegroundWindow();
    if (!w || !GetClientRect(w, &rc) || rc.right < 320 || rc.bottom < 240) return;
    int W = rc.right, H = rc.bottom;
    int fh = ((int (__cdecl*)(int))0x5185B0)(g_drawFont); if (fh <= 4 || fh > 200) fh = 20;
    volatile DWORD* color = (volatile DWORD*)0x91327C; DWORD saved = *color;
    char name[64]; snprintf(name, sizeof(name), "%s%s", g_nameBuf, g_nameFresh ? "" : "_");
    const bool kb = g_kbUsed || !g_pad;
    char hint[160];
    if (kb) snprintf(hint, sizeof(hint), "Type a name.   Enter done   Esc cancel");
    else snprintf(hint, sizeof(hint), "%s type   %s delete   %s space   %s done", EnhBtn(P_SOUTH), EnhBtn(P_EAST), EnhBtn(P_WEST), EnhBtn(P_START));
    if (B5Ready()) {
        g_b5k = W / 1280.0f; g_b5ky = H / 800.0f;
        const float k = 17.0f / fh; const int f = g_drawFont;
        const int bx = 330, by = 220, bw = 620, bh = 360, kw = 54, gap = 6, kx = bx + (bw - (10 * kw + 9 * gap)) / 2;
        B5Fill(0, 0, 1280, 800, 0, 0, 0, 120);
        B5Fill(bx, by, bw, bh, 12, 12, 12, 250);
        B5Fill(bx, by, bw, 3, 0xB2, 0x18, 0x18, 255);
        B5Text(bx + 24, by + 18, g_nameGroup.empty() ? "KIT NAME" : ("KIT NAME   (" + g_nameGroup + ")").c_str(), 0x1818B2, k, f);
        B5Fill(bx + 24, by + 50, bw - 48, 34, 40, 40, 40, 255);
        B5Text(bx + 34, by + 56, name, g_nameFresh ? 0x969696 : 0xFFFFFF, k * 1.15f, f);
        if (g_nameFresh) B5Text(bx + 34, by + 88, "(the first key you type replaces it)", 0x808080, k * 0.8f, f);
        for (int r = 0; r < 4; ++r) for (int c = 0; c < 10; ++c) {
            int x = kx + c * (kw + gap), y = by + 116 + r * 42; bool sel = !kb && g_oskSel == r * 10 + c;
            B5Fill(x, y, kw, 36, sel ? 0xB2 : 45, sel ? 0x18 : 45, sel ? 0x18 : 45, 255);
            char ch[2] = { kOskRows[r][c], 0 };
            if (ch[0] >= 'A' && ch[0] <= 'Z') { size_t n = g_nameFresh ? 0 : strlen(g_nameBuf); bool cap = n == 0 || g_nameBuf[n - 1] == ' '; if (g_nameShift) cap = !cap; if (!cap) ch[0] = (char)(ch[0] - 'A' + 'a'); }
            B5Text(x + (kw - B5TextW(ch, f, k)) / 2, y + 7, ch, 0xEBEBEB, k, f);
        }
        for (int i = 0; i < 5; ++i) {
            int x = kx + i * 2 * (kw + gap), y = by + 116 + 4 * 42, ww = 2 * kw + gap; bool sel = !kb && g_oskSel == 40 + i * 2;
            bool on = i == 0 && g_nameShift;
            B5Fill(x, y, ww, 36, sel ? 0xB2 : on ? 90 : 45, sel ? 0x18 : on ? 90 : 45, sel ? 0x18 : on ? 90 : 45, 255);
            B5Text(x + (ww - B5TextW(kOskWide[i], f, k)) / 2, y + 7, kOskWide[i], 0xEBEBEB, k, f);
        }
        B5Text(bx + 24, by + bh - 30, hint, 0xC8C8C8, k * 0.9f, f);
        PaperColor(255, 255, 255, 255);
    } else {                                   // old layout: text only
        int lh = fh + fh / 4, x = (int)(W * 0.06f), y = (int)(H * 0.55f);
        char line[200]; snprintf(line, sizeof(line), "KIT NAME:  %s", name); EnhText(x, y, line, 0xFFFFFF); y += lh * 2;
        if (!kb) {
            for (int r = 0; r < 5; ++r) {
                line[0] = 0;
                if (r < 4) for (int c = 0; c < 10; ++c) { char b[8]; snprintf(b, sizeof(b), g_oskSel == r * 10 + c ? "[%c]" : " %c ", kOskRows[r][c]); strcat(line, b); }
                else for (int i = 0; i < 5; ++i) { char b[24]; snprintf(b, sizeof(b), g_oskSel == 40 + i * 2 ? "[%s] " : " %s  ", kOskWide[i]); strcat(line, b); }
                EnhText(x, y, line, 0xB0B0B0); y += lh;
            }
            y += lh / 2;
        }
        EnhText(x, y, hint, 0xB0B0B0);
    }
    *color = saved;
}
// v1.151: mouse cursor of the Extended menu - an arrow made of thin bars (black outline, white inside)
static void B5Cursor()
{
    if (!g_menuMouse || !g_mcShow) return;
    int x = (int)g_mcX, y = (int)g_mcY;
    if (!B5Ready()) {                                    // v1.152: no menu art loaded (paper menu) - a text marker
        float kk = 0.9f * g_b5ky; char c[2] = { '+', 0 };
        *(volatile DWORD*)0x91327C = 0xFF2020FF;
        ((TextK_t)0x518800)(B5X(x - 4), B5Y(y - 8), FBits(kk), FBits(kk), c, g_drawFont, g_drawSx, g_drawSy);
        return;
    }
    for (int i = 0; i < 20; ++i) { int w = i < 14 ? i * 2 / 3 + 3 : 4; B5Fill(x - 1, y + i - 1, w + 1, 2, 0, 0, 0, 255); }
    for (int i = 0; i < 17; ++i) { int w = i < 13 ? i * 2 / 3 + 1 : 2; B5Fill(x, y + i, w, 1, 255, 255, 255, 255); }
}
static void EnhDrawB5(int W, int H, int fh)
{
    g_b5k = W / 1280.0f; g_b5ky = H / 800.0f;
    g_mcRowN = 0; g_mcPageN = 0; g_mcLayoutOk = true;   // v1.151: mouse hit areas of this frame
    const int fUI = g_drawFont, fTitle = 1;
    const float kUI = 17.0f / (fh > 0 ? fh : 15);       // row text ~17 design px tall
    const float kSide = 17.0f / (fh > 0 ? fh : 15);
    int tfh = 22; __try { tfh = ((int (__cdecl*)(int))0x5185B0)(fTitle); } __except (1) { tfh = 22; }
    if (tfh <= 4) tfh = 22;
    const DWORD cWhite = 0xEBEBEB, cGrey = 0x969696, cVal = 0xC8C8C8, cRed = 0x1818B2, cInk = 0x1E1A1C, cHelp = 0xC8C8C8;
    char line[200], up[120];
    // dim the paused game, sidebar, torn edge, skull
    B5Fill(0, 0, 1280, 800, 0, 0, 0, 205);           // v1.07: darker (user: the black looked faded)
    B5Fill(0, 0, 262, 800, 0, 0, 0, 255);
    B5Pic(1, 232, 0, 60, 800, 255, 255, 255, 255);
    B5Pic(0, 0, 470, 250, 290, 255, 255, 255, 240);
    // logo
    if (!g_enhFromOptions) {                 // v1.05: from Options the game's own title bar + paper panel sit here
        B5Text(28, 34, "EXTENDED", cWhite, 37.0f / tfh, fTitle);
        B5Text(28, 74, "CUT", cRed, 37.0f / tfh, fTitle);
    }
    // pages
    const int pcV = EnhPagesVisible();
    int py = 165, pstep = pcV > 8 ? 380 / pcV : 44;
    for (int i = 0; i < pcV; ++i) { int p = EnhPageAt(i);
        B5Upper(up, kEnhPages[p], sizeof(up));
        McAddTab(p, 0, py - 8, 230, py + 30);   // v1.151
        float pk = kSide; int pw = B5TextW(up, fUI, pk);
        if (pw > 160) pk *= 160.0f / pw;                     // v1.08: long page names fit the bar / edge
        if (p == g_enhPage) {
            B5Pic(3, 2, py - 6, 210, 40, 255, 255, 255, 255);
            B5Pic(2, 8, py - 2, 26, 26, 178, 24, 24, 255);
            B5Text(44, py, up, cInk, pk, fUI);
        } else B5Text(44, py, up, cGrey, pk, fUI);
        py += pstep;
    }
    // page title
    B5Upper(up, kEnhPages[g_enhPage], sizeof(up));
    B5Text(312, 62, up, 0x000000, 40.0f / tfh, fTitle);
    B5Text(310, 60, up, cWhite, 40.0f / tfh, fTitle);
    const int x0 = 310, xr = 900, step = 32;
    int y = 120;
    if (g_achDetail != -2 && g_enhPage == 7) {      // v0.72 level page keeps its own drawing, in the content area
        int lh = B5Y(step); if (lh < fh + 2) lh = fh + 2;
        AchDrawLevelPage(B5X(x0), B5Y(y), W, H, fh, lh, (int)(fh * g_enhCharW + 0.5f), cWhite, cGrey, 0x707070, false, cRed);
        B5Cursor();   // v1.151
        return;
    }
    static int vis[kEnhCount];
    int n = EnhVisible(g_enhPage, vis);
    static int scroll = 0, scrollPage = -1;
    if (scrollPage != g_enhPage) { scroll = 0; scrollPage = g_enhPage; }
    int rows = (700 - y) / step; if (rows < 5) rows = 5;
    if (n <= rows) scroll = 0;
    else {
        if (g_enhSel < scroll) scroll = g_enhSel;
        if (g_enhSel >= scroll + rows) scroll = g_enhSel - rows + 1;
        if (scroll > n - rows) scroll = n - rows;
        if (scroll < 0) scroll = 0;
    }
    if (scroll > 0) B5Text(x0, y - 22, "...", cGrey, kUI, fUI);
    for (int k = scroll; k < n && k < scroll + rows; ++k) {
        const EnhItem& it = kEnh[vis[k]];
        bool sel = k == g_enhSel;
        B5Upper(up, it.label, sizeof(up));
        if (it.kind == EK_HEADER) {
            int hi = vis[k];
            McAddRow(k, 296, y - 6, 930, y + 26);   // v1.151
            if (g_secOpen[hi]) snprintf(line, sizeof(line), "- %s -", up); else snprintf(line, sizeof(line), "+ %s (%d)", up, EnhSectionSize(hi));
            if (sel) B5Pic(3, x0 - 14, y - 6, xr - x0 + 30, 30, 255, 255, 255, 255);
            float hk = kUI * 0.88f; int hw = B5TextW(line, fUI, hk);
            if (hw > xr - x0) hk *= (float)(xr - x0) / hw;      // v1.07: long headings fit the row
            B5Text(x0, y + 2, line, sel ? cInk : cRed, hk, fUI);
            y += step; continue;
        }
        const char* need = EnhNeeds(it);
        if (it.pad >= 0) snprintf(line, sizeof(line), "%s  %s", EnhBtn(it.pad), up); else snprintf(line, sizeof(line), "%s", up);
        if (sel) B5Pic(3, x0 - 14, y - 6, xr - x0 + 30, 30, 255, 255, 255, 255);
        // v1.08: label and value never overlap - the value shrinks first (to 70 %), then the label
        char vt[96] = "";
        if (it.kind != EK_ACTION) { char v0[48]; EnhValueText(it, v0, sizeof(v0)); char u0[64]; B5Upper(u0, v0, sizeof(u0)); snprintf(vt, sizeof(vt), sel ? "<  %s  >" : "%s", u0); }
        float lk = kUI, vk = kUI;
        { int lw = B5TextW(line, fUI, lk), vw = vt[0] ? B5TextW(vt, fUI, vk) : 0, room = xr - x0 - 24;
          if (lw + vw > room && vw > 0) { float f = (float)(room - lw) / vw; if (f < 0.7f) f = 0.7f; vk *= f; vw = B5TextW(vt, fUI, vk); }
          if (lw + vw > room) lk *= (float)(room - vw) / (lw > 0 ? lw : 1); }
        B5Text(x0, y, line, sel ? cInk : need ? 0x707070 : cWhite, lk, fUI);
        char v[48];
        if (it.kind == EK_ACTION) {
            McAddRow(k, 296, y - 6, 930, y + 26);   // v1.151
            if (sel && !(g_enhPage == 7 && it.label == g_achRowLabel[0])) {
                snprintf(line, sizeof(line), "%s  %s", EnhBtn(P_SOUTH), AchRowLevel(it.label) != -2 ? "OPEN" : "CONFIRM");   // v1.164 (user): was "DO IT"
                B5Text(xr - B5TextW(line, fUI, kUI), y, line, cRed, kUI, fUI);
            }
        } else {
            (void)v;
            int vw = B5TextW(vt, fUI, vk);
            McAddRow(k, 296, y - 6, 930, y + 26, xr - vw, vw);   // v1.151
            B5Text(xr - vw, y + (int)((kUI - vk) * 8), vt, sel ? cRed : need ? 0x707070 : cVal, vk, fUI);
        }
        y += step;
    }
    if (scroll + rows < n) B5Text(x0, y, "...", cGrey, kUI, fUI);
    // help box
    if (g_enhSel < n) {
        char hb[160]; const char* help = EnhHelpOf(vis[g_enhSel], hb, sizeof(hb));
        B5Upper(up, kEnh[vis[g_enhSel]].label, sizeof(up));
        // v1.07: the box fits its text (user: a fixed box covered long rows for no reason)
        int tl = B5Wrap(958, 140, 275, 26, up, cRed, 20.0f / tfh, fTitle, 3, false);
        int hl2 = help ? B5Wrap(958, 0, 275, 22, help, cHelp, kUI * 0.92f, fUI, 14, false) : 0;
        int boxH = 20 + tl * 26 + (hl2 ? 18 + hl2 * 22 : 0) + 16;
        B5Fill(940, 120, 310, boxH, 0, 0, 0, 235);
        int hl = B5Wrap(958, 140, 275, 26, up, cRed, 20.0f / tfh, fTitle, 3);
        if (help) B5Wrap(958, 140 + hl * 26 + 18, 275, 22, help, cHelp, kUI * 0.92f, fUI, 14);
    }
    // button line, right of the sidebar
    if (g_mcUsed) snprintf(line, sizeof(line), "CLICK SELECT     CLICK LEFT / RIGHT OF A VALUE CHANGE     WHEEL MOVE     R DEFAULT     RIGHT-CLICK SAVE & CLOSE");   // v1.151
    else if (g_kbUsed) snprintf(line, sizeof(line), "ARROWS MOVE / CHANGE     Q E PAGE     TAB SECTION     R DEFAULT     ESC SAVE & CLOSE");   // v1.48
    else snprintf(line, sizeof(line), "%s %s CHANGE     %s %s PAGE     %s %s SECTION     %s DEFAULT     %s SAVE & CLOSE",
             EnhBtn(P_DLEFT), EnhBtn(P_DRIGHT), EnhBtn(P_LB), EnhBtn(P_RB), EnhBtn(P_LT), EnhBtn(P_RT), EnhBtn(P_WEST), EnhBtn(P_EAST));
    B5Text(310, 754, line, cGrey, kUI * 0.95f, fUI);
    if (g_enhStatus[0] && GetTickCount() - g_enhStatusAt < 3000) B5Text(310, 726, g_enhStatus, cWhite, kUI * 0.9f, fUI);
    else if (g_enhDirty) B5Text(310, 726, "Changed - saved to ExtendedCut.ini when you close", 0x808080, kUI * 0.9f, fUI);
    B5Cursor();   // v1.151
}
extern bool g_frameEndHooked;
extern volatile bool g_inFrameEnd;   // v1.03: the B5 menu is drawn last, right before EndScene
static bool g_menuDrawnNow = false;        // v1.62: the open menu was drawn in this call (the name box goes on top)
static void NameEditDraw();
static void EnhDrawMenu();
static void EnhDraw()
{
    g_menuDrawnNow = false;
    EnhDrawMenu();
    if (g_menuDrawnNow && g_nameEdit) NameEditDraw();
}
static void EnhDrawMenu()
{
    CostumeKeyTick();   // v1.12
    {   // v1.03: the new layout is drawn at the end of the frame (over the game's own Options panel / in-game menu,
        // which the game draws AFTER the pause / text hooks - laptop screenshots Nov 20); everything else as before
        bool b5 = (g_enhOpen && !g_showLayout && g_enhLayout == 1 && (!g_enhFromOptions || PausedInLevel())) || PaperLate();   // v1.38: + paper in a level
        if (g_frameEndHooked && b5 != g_inFrameEnd) return;
        if (!g_frameEndHooked && g_inFrameEnd) return;
    }
    bool plain = PlainPause();
    bool pausePic = plain && g_betaPausePic && g_pausePicLoaded;   // v0.50.9
    if (!g_enhOpen && !(plain && g_enhPauseHint && (g_pad || g_menuKeyVk)) && !pausePic) return;   // v1.48: + keyboard
    if (!PickScale(&g_drawSx, &g_drawSy)) {
        static bool logged = false;
        if (!logged) { logged = true; Log("enhancements: no game text seen yet - menu not drawn"); }
        return;
    }
    g_drawFont = EnhFont();
    RECT rc = {}; HWND w = GetActiveWindow(); if (!w) w = GetForegroundWindow();
    if (!w || !GetClientRect(w, &rc) || rc.right < 320 || rc.bottom < 240) return;
    int W = rc.right, H = rc.bottom;
    int fh = ((int (__cdecl*)(int))0x5185B0)(g_drawFont);
    if (fh <= 4 || fh > 200) fh = 20;
    int lh = fh + fh / 4;
    // v0.31.4: opened from the game's Options = drawn on notebook paper like the game's own menus: black text,
    // dark red selection (colour values are 0xBBGGRR)
    const bool paper = g_enhOpen && g_enhFromOptions;
    const DWORD kWhite = paper ? 0x000000 : 0xFFFFFF, kRed = paper ? 0x1818B0 : 0x3838E0,
                kGrey = paper ? 0x383838 : 0xB0B0B0, kDim = paper ? 0x707070 : 0x808080;
    volatile DWORD* color = (volatile DWORD*)0x91327C;
    DWORD saved = *color;
    char line[160];
    if (!g_enhOpen) {
        if (pausePic) { EnhLayout(W, H, fh, false); PaperColor(255, 255, 255, 255); *color = saved; }   // v0.50.9: replaces the pause screen
        if (!(g_enhPauseHint && (g_pad || g_menuKeyVk))) { *color = saved; return; }
        if (g_pad) snprintf(line, sizeof(line), "%s  Extended Menu", EnhBtn(g_enhOpenBtn));
        else { Target t; t.kind = T_KEY; t.value = g_menuKeyVk; char kn[32]; TargetText(t, kn, sizeof(kn));
               snprintf(line, sizeof(line), "%s  Extended Menu", kn); }   // v1.48
        EnhText((int)(W * 0.04f), H - lh * 2, line, kGrey);
        *color = saved;
        return;
    }
    if (g_showLayout) { EnhLayout(W, H, fh); PaperColor(255, 255, 255, 255); *color = saved; return; }   // v0.33
    g_menuDrawnNow = true;
    // v1.02: opened from the Options list INSIDE a level = the B5 layout too (the paper look needs the main menu's
    // notebook, which a level does not load - GitHub #1)
    if (PaperLate()) { EnhDrawPaper(W, H, fh); PaperColor(255, 255, 255, 255); *color = saved; return; }   // v1.38: paper in a level (pause + Y or Options)
    if (paper && PausedInLevel() && g_enhLayout == 1 && B5Ready()) { EnhDrawB5(W, H, fh); PaperColor(255, 255, 255, 255); *color = saved; return; }
    if (paper) { EnhDrawPaper(W, H, fh); PaperColor(255, 255, 255, 255); *color = saved; return; }   // v0.32
    if (g_enhLayout == 1 && B5Ready()) { EnhDrawB5(W, H, fh); PaperColor(255, 255, 255, 255); *color = saved; return; }   // v1.01
    g_mcLayoutOk = false;   // v1.151
    int x0 = (int)(W * g_enhX), y = (int)(H * g_enhY);
    // v0.31.5: from Options, line up with the game's own lists (Controls / Game Settings start at x 60, y ~105 px)
    if (paper) { x0 = W * 60 / 1280; y = H * 104 / 800; }
    // v0.20.1: the game's text coordinates are NOT the window's pixels (v0.20 put the values at 42 % of the
    // window width = off screen), so the layout is measured in characters of the menu font instead.
    // This font is about 0.8 x its height wide per character ([Enhancements] CharWidth).
    int cw = (int)(fh * g_enhCharW + 0.5f); if (cw < 4) cw = 4;
    int firstItem, nItems = EnhPageItems(g_enhPage, &firstItem), longest = 0;
    for (int k = 0; k < nItems; ++k) { int l = (int)strlen(kEnh[firstItem + k].label) + (kEnh[firstItem + k].pad >= 0 ? 3 : 0); if (l > longest) longest = l; }
    int xv = g_enhValCol > 0 ? x0 + (int)(W * g_enhValCol) : x0 + (longest + 5) * cw;
    EnhText(x0, y, "EXTENDED MENU", kWhite);
    y += lh + lh / 2;
    int x = x0;
    int tabsC = 0;   // v0.52: same fallback as the paper menu when the 8 tabs do not fit
    const int pcV = EnhPagesVisible();
    for (int i = 0; i < pcV; ++i) tabsC += (int)strlen(kEnhPages[EnhPageAt(i)]) + 3;
    if (x0 + tabsC * cw < W - x0 / 2) {
        for (int i = 0; i < pcV; ++i) { int p = EnhPageAt(i);
            snprintf(line, sizeof(line), p == g_enhPage ? "[%s]" : " %s ", kEnhPages[p]);
            EnhText(x, y, line, p == g_enhPage ? kRed : kDim);
            x += (int)(strlen(line) + 1) * cw;
        }
    } else {
        int cp = EnhPagePos(g_enhPage), pv = EnhPageAt((cp + pcV - 1) % pcV), nx = EnhPageAt((cp + 1) % pcV);
        snprintf(line, sizeof(line), "< %s ", kEnhPages[pv]); EnhText(x, y, line, kDim); x += (int)(strlen(line) + 1) * cw;
        snprintf(line, sizeof(line), "[%s]", kEnhPages[g_enhPage]); EnhText(x, y, line, kRed); x += (int)(strlen(line) + 1) * cw;
        snprintf(line, sizeof(line), " %s >  (page %d/%d)", kEnhPages[nx], cp + 1, pcV); EnhText(x, y, line, kDim);
    }
    y += lh + lh / 2;
    if (g_achDetail != -2 && g_enhPage == 7) { AchDrawLevelPage(x0, y, W, H, fh, lh, cw, kWhite, kGrey, kDim, false, kRed); *color = saved; return; }   // v0.72
    static int vis[kEnhCount];
    int n = EnhVisible(g_enhPage, vis);
    // v0.29: long pages scroll - keep the selected row (and its heading) on screen
    static int scroll = 0, scrollPage = -1;
    if (scrollPage != g_enhPage) { scroll = 0; scrollPage = g_enhPage; }
    int rows = (int)((H * 0.86f - y - lh * 4) / lh); if (rows < 5) rows = 5;
    if (n <= rows) scroll = 0;
    else {
        int want = g_enhSel; if (want > 0 && false) --want;
        if (want < scroll) scroll = want;
        if (g_enhSel >= scroll + rows) scroll = g_enhSel - rows + 1;
        if (scroll > n - rows) scroll = n - rows;
        if (scroll < 0) scroll = 0;
    }
    if (scroll > 0) { EnhText(x0, y, "   ...", kDim); }
    y += lh;
    for (int k = scroll; k < n && k < scroll + rows; ++k) {
        const EnhItem& it = kEnh[vis[k]];
        bool sel = k == g_enhSel;
        if (it.kind == EK_HEADER) {                    // v0.56: folding section heading
            int hi = vis[k];
            if (g_secOpen[hi]) snprintf(line, sizeof(line), "%s-  %s", sel ? "> " : "", it.label);
            else snprintf(line, sizeof(line), "%s+  %s   (%d)", sel ? "> " : "", it.label, EnhSectionSize(hi));
            EnhText(x0, y, line, sel ? kRed : kGrey); y += lh; continue;
        }
        const char* need = EnhNeeds(it);
        if (it.pad >= 0) snprintf(line, sizeof(line), "%s%s  %s", sel ? "> " : "  ", EnhBtn(it.pad), it.label);
        else             snprintf(line, sizeof(line), "%s%s", sel ? "> " : "  ", it.label);
        EnhText(x0, y, line, sel ? kRed : need ? kDim : kWhite);
        char v[48]; EnhValueText(it, v, sizeof(v));
        if (it.kind == EK_ACTION) snprintf(line, sizeof(line), "%s", sel ? EnhBtn(P_SOUTH) : "");
        else if (sel)             snprintf(line, sizeof(line), "<  %s  >", v);
        else                      snprintf(line, sizeof(line), "   %s", v);
        EnhText(xv, y, line, sel ? kRed : need ? kDim : kWhite);
        y += lh;
    }
    if (scroll + rows < n) EnhText(x0, y, "   ...", kDim);
    y += lh + lh / 2;
    if (g_enhSel < n) {
        const EnhItem& it = kEnh[vis[g_enhSel]];
        const char* help = it.help;
        char hb[120];
        if (it.kind == EK_HEADER) help = g_secOpen[vis[g_enhSel]] ? (g_kbUsed ? "Enter or left: close this section" : "A or left: close this section") : (g_kbUsed ? "Enter or right: open this section" : "A or right: open this section");
        if (it.kind == EK_ACTION && AchRowLevel(it.label) != -2) help = "Press A to see every achievement of this level";   // v0.72
        if (const char* nd = (it.kind == EK_HEADER) ? nullptr : EnhNeeds(it)) help = nd;
        if (it.kind == EK_BIND || it.kind == EK_BIND_HOSTAGE) {
            int a = ActionOf(*(Target*)it.ptr);
            if (a < 0)                                   BindIniHelp(*(Target*)it.ptr, hb, (int)sizeof(hb));
            else if (a == 0 && it.kind == EK_BIND_HOSTAGE) snprintf(hb, sizeof(hb), "While holding a shield this button does its normal action");
            else if (a == 0)                             snprintf(hb, sizeof(hb), "This button does nothing");
            else snprintf(hb, sizeof(hb), "Sends %s%s", kActions[a].keyName,
                          it.pad == P_BACK && kActions[a].t.value != VK_ESCAPE ? " - keep In-game menu on a button" : "");
            help = hb;
        }
        if (help) y += (EnhHelpWrapped(x0, y, W - x0 - (int)(W * 0.04f), lh, help, kGrey) - 1) * lh;
    }
    y += lh * 2;
    if (g_kbUsed) snprintf(line, sizeof(line), "Arrows move / change    Q E tab    Tab section    R default    Esc save & close");   // v1.48
    else snprintf(line, sizeof(line), "%s %s change    %s %s tab    %s %s section    %s default    %s save & close",
             EnhBtn(P_DLEFT), EnhBtn(P_DRIGHT), EnhBtn(P_LB), EnhBtn(P_RB), EnhBtn(P_LT), EnhBtn(P_RT), EnhBtn(P_WEST), EnhBtn(P_EAST));
    EnhText(x0, y, line, kGrey);
    y += lh;
    if (g_enhStatus[0] && GetTickCount() - g_enhStatusAt < 3000) EnhText(x0, y, g_enhStatus, kWhite);
    else if (g_enhDirty) EnhText(x0, y, "Changed - saved to ExtendedCut.ini when you close", kDim);
    *color = saved;
}

static void __cdecl OnDrawPoint(int src)          // 0 = pause screen, 1 = hints
{
    DWORD t = GetTickCount();
    if (src == 0) {
        ++g_pauseCalls;
        if (t - g_lastPauseDraw < 100) { if (++g_pauseStreak >= 5 && !g_pauseEveryFrame) { g_pauseEveryFrame = true; Log("pause screen is drawn every frame - menu drawn there"); } }
        else g_pauseStreak = 0;
        g_lastPauseDraw = t;
    } else {
        ++g_hintCalls;
        if (g_pauseEveryFrame && t - g_lastPauseDraw < 250) return;   // the pause screen hook draws
    }
    if (g_enhFromOptions || g_showLayout) return;                     // v0.31 / v0.33: drawn from the text hook
    if (g_drawnFrame == g_frameNo) return;                            // once per frame
    g_drawnFrame = g_frameNo;
    static int fails = 0;
    __try { EnhDraw(); } __except (1) { if (fails++ < 5) Log("enhancements: drawing failed (exception)"); }
}
// v0.50.10: with the controller pause screen on, the game's own pause drawing (pause_bg + the "PAUSE" graphic) is
// skipped - only while the plain pause screen shows and the Extended menu is closed (the menu keeps the game's screen)
static int __cdecl PauseDrawSkip()
{
    return (g_betaPausePic && g_pausePicLoaded && !g_enhOpen && g_layoutTex >= 0) ? 1 : 0;
}
static __declspec(naked) void Hook_PauseDraw()
{
    __asm {
        pop  dword ptr [g_retPause]    // caller's return address (not recursive)
        pushad
        call PauseDrawSkip             // v0.50.10: 1 = the controller picture replaces the game's pause screen
        mov  [esp + 0x1C], eax
        popad
        test eax, eax
        jnz  skip_game_pause
        call dword ptr [g_fnPause]     // the game's pause screen, arguments / registers untouched
    skip_game_pause:
        pushad
        push 0
        call OnDrawPoint
        add  esp, 4
        popad
        push dword ptr [g_retPause]
        ret
    }
}
static __declspec(naked) void Hook_HintDraw()
{
    __asm {
        pop  dword ptr [g_retHint]
        call dword ptr [g_fnHint]
        pushad
        push 1
        call OnDrawPoint
        add  esp, 4
        popad
        push dword ptr [g_retHint]
        ret
    }
}
// v0.31: while the menu is open from Options, the game's menu text is hidden and the menu is drawn once per frame
// at the first game text of the frame (works in the main menu too, where the pause-screen hook never runs).
// A new frame = more than 4 ms since the previous game text.
static void __cdecl OnTextGate()
{
    g_skipText = 0;
    if (!g_enhOpen || (!g_enhFromOptions && !g_showLayout)) return;   // v0.33: also for the layout picture
    g_skipText = (g_textCaller == 0x48CE49 && g_enhLayout == 1 && PausedInLevel()) ? 0 : 1;   // v1.05: rows rewritten above
    // v0.31.3: draw with the LAST game text of the frame (= after the menu's paper panels and backgrounds):
    // the number of texts per frame is learned from the previous frame; if a frame ends without a draw (the count
    // changed), the menu is drawn at the first text of the next frame instead.
    // v1.06: back to "the previous frame's text count" (v0.31.3). v0.97's "smallest count of the last 8 frames" drew the
    // menu too EARLY on frames with more texts (= under the game's later panels) -> it made the main-menu Options
    // screen flicker (user Nov 21). GitHub #1's real cause was the stand-in notebook (fixed v1.02).
    static LARGE_INTEGER last = {};
    static int count = 0, prevCount = 0; static bool drawn = false;
    LARGE_INTEGER now; QueryPerformanceCounter(&now);
    bool newFrame = (now.QuadPart - last.QuadPart) * 1000 > g_qpf.QuadPart * 4;
    last = now;
    bool draw = false;
    if (newFrame) { if (!drawn && count > 0) draw = true; prevCount = count; count = 0; drawn = false; }
    ++count;
    if (!drawn && prevCount > 0 && count == prevCount) draw = true;
    if (!draw || drawn) return;
    drawn = true;
    static int fails = 0;
    __try { EnhDraw(); } __except (1) { if (fails++ < 5) Log("enhancements: drawing failed (exception)"); }
}
static __declspec(naked) void Hook_TextWatch()
{
    __asm {
        pushad
        lea  eax, [esp + 32]           // -> return address, then x, y, text, font, sx, sy
        push eax
        call OnTextDrawn
        add  esp, 4
        call OnTextGate
        popad
        cmp  byte ptr [g_skipOnce], 0       // v0.53: the 2004 HUD drew this text itself
        jne  skiponce
        cmp  byte ptr [g_skipText], 0
        jne  skip
        cmp  byte ptr [g_hudScaling], 0
        jne  scaled
        jmp  dword ptr [g_fnText]      // DrawGameText, unchanged
    scaled:
        jmp  HudText                   // v0.42: HUD text, enlarged (same cdecl arguments)
    skiponce:
        mov  byte ptr [g_skipOnce], 0
    skip:
        xor  eax, eax                  // cdecl: the caller removes the arguments
        ret
    }
}

static void InstallHudScale()
{
    PatchCall(0x45DA12, (void*)Hook_HudRender, 0x465530);
    PatchCallsTo(0x401000, 0x5EB000, 0x510C80, (void*)HudPic80, "picture draw (HUD size)");
    PatchCallsTo(0x401000, 0x5EB000, 0x510C20, (void*)HudPic20, "stretched picture draw (HUD size)");
    PatchCallsTo(0x401000, 0x5EB000, 0x510BE0, (void*)HudQuad, "quad draw (HUD size)");
    PatchCallsTo(0x401000, 0x5EB000, 0x510870, (void*)HudViewport, "clip area (HUD size)");   // v0.82
    PatchCall(0x465679, (void*)Hook_HudMeterCall, 0x464150);   // v1.56: interrogation meter = one block
    PatchCall(0x4D9F3D, (void*)Hook_IntBreak, 0x4D04D0);       // v1.69: beta interrogation break rule
    PatchCall(0x46568D, (void*)Hook_HudWheelCall, 0x464990);   // v1.56: choice wheel = one block
    Log("hud size: %s (k %.2f at start), screen %dx%d", kHudScaleNames[g_hudScaleIdx], HudScaleNow(), *(volatile int*)0x913250, *(volatile int*)0x913254);
}

static void InstallEnhancements()
{
    char ini[MAX_PATH]; snprintf(ini, sizeof(ini), "%s\\ExtendedCut.ini", g_dir);
    char buf[64];
    GetPrivateProfileStringA("Enhancements", "OpenButton", "Y", buf, sizeof(buf), ini);
    for (char* c = buf; *c; ++c) if (*c == ';' || *c == ' ' || *c == '\t') { *c = 0; break; }
    g_enhOpenBtn = P_NORTH;
    for (int i = 0; i < P_COUNT; ++i) if (!_stricmp(buf, kPadNames[i])) g_enhOpenBtn = i;
    if (g_enhOpenBtn >= P_LS_UP) g_enhOpenBtn = P_NORTH;
    g_enhPauseHint = (int)GetPrivateProfileIntA("Enhancements", "PauseHint", 1, ini);
    g_menuMouse = (int)GetPrivateProfileIntA("Enhancements", "MenuMouse", 1, ini);   // v1.151
    { char mb[32]; GetPrivateProfileStringA("Enhancements", "MouseSpeed", "1.0", mb, sizeof(mb), ini);
      g_menuMouseSpeed = (float)atof(mb); if (g_menuMouseSpeed < 0.2f || g_menuMouseSpeed > 5.0f) g_menuMouseSpeed = 1.0f; }
    {   // v1.48: keyboard key for the Extended menu (empty / NONE = none)
        char kk[32]; GetPrivateProfileStringA("Enhancements", "KeyboardKey", "F2", kk, sizeof(kk), ini);
        for (char* c = kk; *c; ++c) if (*c == ';' || *c == ' ' || *c == '\t') { *c = 0; break; }
        g_menuKeyVk = 0;
        if (kk[0] && _stricmp(kk, "NONE")) { Target t = ParseTarget(kk); if (t.kind == T_KEY) g_menuKeyVk = t.value; }
        Log("enhancements: keyboard key %s", g_menuKeyVk ? kk : "none");
    }
    auto F = [&](const char* k, float def, float lo, float hi) {
        GetPrivateProfileStringA("Enhancements", k, "", buf, sizeof(buf), ini);
        float v = buf[0] ? (float)atof(buf) : def;
        return v < lo ? lo : v > hi ? hi : v;
    };
    g_enhX = F("MenuX", 0.15f, 0, 0.9f);
    g_enhY = F("MenuY", 0.14f, 0, 0.9f);
    g_enhValCol = F("ValueColumn", 0.0f, 0.0f, 0.9f);             // 0 = automatic (after the longest name)
    g_enhCharW = F("CharWidth", 0.8f, 0.3f, 2.0f);
    InitActions();
    EnsureDefaultsFile();
    // v1.39 (user: the paper is for the game's in-game menu -> Options -> Extended Menu; pause + Y keeps the new dark
    // menu): once - Layout back to 1 (v1.38 had set 0) and the Cheats & Debug tab on; after that the player's choice stays
    if (!GetPrivateProfileIntA("Enhancements", "MenuLook139", 0, ini)) {
        WritePrivateProfileStringA("Enhancements", "Layout", "1", ini);
        WritePrivateProfileStringA("Enhancements", "DeveloperMode", "1", ini);
        WritePrivateProfileStringA("Enhancements", "MenuLook139", "1", ini);
        WritePrivateProfileStringA("Enhancements", "MenuLook138", NULL, ini);
        g_devMode = 1;
        Log("menu: v1.39 - pause + Y = the dark menu, Options route = paper, Cheats & Debug tab on (once)");
    }
    g_enhLayout = GetPrivateProfileIntA("Enhancements", "Layout", 1, ini);   // v1.01: 1 = B5, 0 = old text layout
    GetPrivateProfileStringA("Enhancements", "Font", "Interface", buf, sizeof(buf), ini);
    for (char* c = buf; *c; ++c) if (*c == ';' || *c == ' ' || *c == '\t') { *c = 0; break; }
    g_enhFontSel = !_stricmp(buf, "Title") ? 1 : !_stricmp(buf, "Hud") ? 2 : !_stricmp(buf, "Current") ? 3 : 0;

    g_hookedText  = PatchCallsTo(0x401000, 0x5EB000, 0x5186B0, (void*)Hook_TextWatch, "text draw (watched)");
    g_hookedPause = PatchCallsTo(0x401000, 0x5EB000, 0x461D50, (void*)Hook_PauseDraw, "pause screen draw");
    g_hookedHint  = PatchCallsTo(0x401000, 0x5EB000, 0x467D00, (void*)Hook_HintDraw, "hint draw");
    Log("enhancements menu ready: open with %s on the pause screen", kPadNames[g_enhOpenBtn]);
}

// ---------------------------------------------------------------- v0.9.2: crash reporter
// If the game crashes, write where it happened to ExtendedCut_crash.log (address, registers, stack).
static LONG WINAPI CrashFilter(EXCEPTION_POINTERS* ep)
{
    char path[MAX_PATH]; snprintf(path, sizeof(path), "%s\\ExtendedCut_crash.log", g_dir);
    FILE* f = fopen(path, "a");
    if (f && ep && ep->ExceptionRecord && ep->ContextRecord) {
        EXCEPTION_RECORD* r = ep->ExceptionRecord; CONTEXT* c = ep->ContextRecord;
        SYSTEMTIME st; GetLocalTime(&st);
        fprintf(f, "=== crash %02d:%02d:%02d  code %08lX at %08lX", st.wHour, st.wMinute, st.wSecond,
                r->ExceptionCode, (DWORD)(ULONG_PTR)r->ExceptionAddress);
        if (r->ExceptionCode == 0xC0000005 && r->NumberParameters >= 2)
            fprintf(f, "  (%s address %08lX)", r->ExceptionInformation[0] ? "write to" : "read from", (DWORD)r->ExceptionInformation[1]);
        HMODULE m = nullptr; char mod[MAX_PATH] = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               (LPCSTR)r->ExceptionAddress, &m)) GetModuleFileNameA(m, mod, MAX_PATH);
        fprintf(f, "\n  module %s  (+%lX, base %08lX)\n", mod, (DWORD)(ULONG_PTR)r->ExceptionAddress - (DWORD)(ULONG_PTR)m, (DWORD)(ULONG_PTR)m);   // v0.73.1: offset
        fprintf(f, "  eax %08lX ebx %08lX ecx %08lX edx %08lX esi %08lX edi %08lX ebp %08lX esp %08lX\n",
                c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp, c->Esp);
        fprintf(f, "  stack:");
        DWORD* sp = (DWORD*)c->Esp;
        for (int i = 0; i < 48; ++i) {
            DWORD v = 0;
            __try { v = sp[i]; } __except (1) { break; }
            if (v >= 0x401000 && v < 0x5F5000) fprintf(f, " %08lX", v);   // likely return addresses in pun.exe
        }
        fprintf(f, "\n  interrogation %08lX, hostage %d, menu %d\n", *(DWORD*)0x7E2DBC, (int)g_holdingHostage, (int)g_menuActive);
    }
    if (f) fclose(f);
    Log("CRASH - see ExtendedCut_crash.log");
    return EXCEPTION_CONTINUE_SEARCH;
}

// v0.29.2: bigger "Permanently Loaded Anim Pool" (holds data\perm_mot.vpp). Retail size 0x1C61A0 (1,860,000 bytes)
// leaves almost no room: adding or lengthening Punisher animations fills it, and a full pool makes the game loop
// forever on the first loading screen. The size is a constant in 20 instructions (allocation in the static
// initializer 0x5F3230, end-of-pool math and the "pool exceeded" checks). Patched here, before pun.exe's CRT
// initializers run (pool base 0x676AF0 still 0). [Settings] AnimPoolKB (default 4096, 0 = leave retail size).
static void PatchAnimPool(const char* ini)
{
    const DWORD kRetail = 0x1C61A0;
    static const DWORD imm[20] = {
        0x4197E8, 0x419960, 0x4199CB, 0x45F2AC, 0x45F3EA, 0x45F619, 0x45F8B1, 0x45F8D5, 0x45F94C, 0x49F0CE,
        0x531F22, 0x531F99, 0x53200F, 0x53208A, 0x532100, 0x5321B1, 0x53225C, 0x5322CC, 0x5323AE, 0x5F3244 };
    int kb = (int)GetPrivateProfileIntA("Settings", "AnimPoolKB", 4096, ini);
    if (kb <= 0) { Log("anim pool: retail size (AnimPoolKB=0)"); return; }
    DWORD size = (DWORD)kb * 1024;
    if (size <= kRetail) { Log("anim pool: AnimPoolKB=%d is not bigger than retail (1816) - left as it is", kb); return; }
    if (size > 64u * 1024 * 1024) size = 64u * 1024 * 1024;
    if (*(volatile DWORD*)0x676AF0 != 0) { Log("anim pool: already created before the plugin loaded - not patched"); return; }
    for (DWORD a : imm)
        if (*(DWORD*)a != kRetail) { Log("anim pool: unexpected bytes at %08X (different pun.exe?) - not patched", a - 1); return; }
    for (DWORD a : imm) {
        DWORD old; VirtualProtect((void*)a, 4, PAGE_EXECUTE_READWRITE, &old);
        *(DWORD*)a = size;
        VirtualProtect((void*)a, 4, old, &old);
    }
    Log("anim pool: %u KB (retail 1816 KB), %d sites patched", size / 1024, 20);
}

// v0.58: Level Pool / Permanent Data Pool (notes\RESEARCH_LIMITS.md). Every level .ceg (all its textures, read whole)
// and most level objects live in ONE fixed bump pool of 0x2080000 bytes (32.5 MB) at [0x676AA8]; when a level does not
// fit, the bank loader 0x50CA6E prints "Pool exceeded" and spins (jmp $) = the loading hang with smooth blacks / big
// textures. Same recipe as the anim pool: the size is an imm32 at 84 sites (+ 12 "size-1" top resets), patched before
// the CRT initializers allocate it (0x5F3214). The Permanent Data Pool (always-loaded banks, 0x922C80) the same way.
int g_levelPoolMB = 0;
static bool PatchPoolSites(const char* what, const DWORD* sites, int n, DWORD retail, DWORD value)
{
    for (int i = 0; i < n; ++i)
        if (*(DWORD*)sites[i] != retail) { Log("%s: unexpected bytes at %08X (different pun.exe?) - not patched", what, sites[i]); return false; }
    for (int i = 0; i < n; ++i) {
        DWORD old; VirtualProtect((void*)sites[i], 4, PAGE_EXECUTE_READWRITE, &old);
        *(DWORD*)sites[i] = value;
        VirtualProtect((void*)sites[i], 4, old, &old);
    }
    return true;
}
static void PatchLevelPools(const char* ini)
{
    static const DWORD lvl[84] = {
        0x438718, 0x438872, 0x4388E6, 0x45F238, 0x45F2D3, 0x462DCB, 0x471141, 0x47A198, 0x47A5F8, 0x47A9F0, 0x47AF38, 0x47B108,
        0x47B2D8, 0x47B4DE, 0x491A3A, 0x4966D2, 0x496B3A, 0x4971DD, 0x497A57, 0x497AFD, 0x498C53, 0x499EE8, 0x49A1C4, 0x49A5C2,
        0x49A939, 0x49AD37, 0x49AEF9, 0x49B169, 0x49B1DC, 0x49B2B8, 0x49B626, 0x49B684, 0x49B6DF, 0x49BA1D, 0x49BD9E, 0x49BFFD,
        0x49C091, 0x49C0F1, 0x49C269, 0x49C2D0, 0x49C44D, 0x49C4D9, 0x49C53D, 0x49C5DB, 0x49C74D, 0x49C803, 0x49D116, 0x49DBEE,
        0x49DD10, 0x49EA44, 0x49F186, 0x4A034C, 0x4A1C74, 0x4A1E54, 0x4A201E, 0x4A2ECD, 0x4A4852, 0x4A4917, 0x4A4A1C, 0x4A4D9B,
        0x4A88CE, 0x4B0B78, 0x4B0C54, 0x4B0E71, 0x4D4B88, 0x4D4C95, 0x4D4EEF, 0x4D4F7F, 0x4D5013, 0x4D5DD1, 0x4D6319, 0x4ED823,
        0x4EED2B, 0x4EEE18, 0x4EEE88, 0x4EEFCB, 0x509750, 0x50CAAD, 0x50FE28, 0x555582, 0x5555FE, 0x55619D, 0x556228,
        0x5F3214 };
    static const DWORD top[12] = { 0x4621C8, 0x471479, 0x485325, 0x49444F, 0x49F578, 0x49F5A2, 0x49F5CC, 0x49F5F6, 0x49F633,
                                   0x49F65D, 0x49F6CD, 0x52792C };
    static const DWORD perm[15] = { 0x461498, 0x461630, 0x462218, 0x462CAF, 0x49F12D, 0x4F885C, 0x50CB06, 0x50F29B, 0x50F303,
                                    0x50FD14, 0x518E8D, 0x524650, 0x524703, 0x5248A2, 0x5F31E4 };
    int mb = (int)GetPrivateProfileIntA("Settings", "LevelPoolMB", 128, ini);   // v0.80: 128 MB by default (Deck: smooth blacks in every heavy level)
    g_levelPoolMB = mb < 0 ? 0 : (mb > 256 ? 256 : mb);
    if (mb > 0) {
        if (mb > 256) mb = 256;
        DWORD size = (DWORD)mb * 1024 * 1024;
        if (size <= 0x2080000) Log("level pool: LevelPoolMB=%d is not bigger than retail (32.5 MB) - left as it is", mb);
        else if (*(volatile DWORD*)0x676AA8 != 0) Log("level pool: already created before the plugin loaded - not patched");
        else {
            // the list may hold a duplicate of the "inside the pool" check; patch each address once
            DWORD uniq[84]; int n = 0;
            for (DWORD a : lvl) { bool dup = false; for (int i = 0; i < n; ++i) if (uniq[i] == a) dup = true; if (!dup && *(DWORD*)a == 0x2080000) uniq[n++] = a; }
            if (n < 84) Log("level pool: only %d of 84 size sites found - not patched", n);
            else if (PatchPoolSites("level pool top", top, 12, 0x207FFFF, size - 1) && PatchPoolSites("level pool", uniq, n, 0x2080000, size))
                Log("level pool: %d MB (retail 32.5 MB), %d + 12 sites patched", mb, n);
        }
    } else Log("level pool: retail size (LevelPoolMB=0)");
    int pmb = (int)GetPrivateProfileIntA("Settings", "PermanentPoolMB", 0, ini);
    if (pmb > 0) {
        if (pmb > 128) pmb = 128;
        DWORD size = (DWORD)pmb * 1024 * 1024;
        if (size <= 0x922C80) Log("permanent pool: PermanentPoolMB=%d is not bigger than retail (9.1 MB) - left as it is", pmb);
        else if (*(volatile DWORD*)0x676A60 != 0) Log("permanent pool: already created - not patched");
        else if (PatchPoolSites("permanent pool", perm, 15, 0x922C80, size)) Log("permanent pool: %d MB (retail 9.1 MB), 15 sites patched", pmb);
    }
}

// v0.59: retail bug fixes + Bone Matrix Pool (notes\RESEARCH_LIMITS.md 2.1 / 3.2). Runs before the CRT initializers.
//  1. Colliding_mesh pool cap check 0x4AD7D9 `cmp [0x6512D8],0x32` reads the ITEM pool counter (header 0x6512C0 +0x18)
//     instead of its own (header 0x628580 +0x18 = 0x628598, see alloc 0x4A9AF0 [ecx+0x73B8]). With >= 50 items it
//     wrongly refuses meshes; with < 50 items and 50 meshes the 51st alloc hits "Pool exceeded" + jmp $ = a hang.
//  2. Bone Matrix Pool (per frame, 0x90 per matrix): 800 -> [Settings] BoneMatrices (default 3200). When full a
//     character is not posed that frame (0x52C389 jg) - many bodies on screen. Sites: malloc 0x5F3304, cap 0x52C385,
//     top reset 0x52C4E1 (size-1) + its static initial value 0x676BE8.
static void PatchRetailFixes(const char* ini)
{
    if (!GetPrivateProfileIntA("Settings", "RetailBugFixes", 1, ini)) { Log("retail fixes: off (RetailBugFixes=0)"); return; }
    if (PatchImm32(0x4AD7DB, 0x006512D8, 0x00628598, "colliding mesh cap counter"))
        Log("retail fix: Colliding_mesh pool cap now checks its own counter (0x4AD7DB)");
    int n = (int)GetPrivateProfileIntA("Settings", "BoneMatrices", 3200, ini);
    if (n > 8000) n = 8000;
    if (n > 800) {
        DWORD size = (DWORD)n * 0x90;
        if (*(volatile DWORD*)0x676BE0 != 0) Log("bone matrix pool: already created - not patched");
        else if (*(DWORD*)0x5F3304 == 0x1C200 && *(DWORD*)0x52C385 == 0x1C200 && *(DWORD*)0x52C4E1 == 0x1C1FF && *(DWORD*)0x676BE8 == 0x1C1FF) {
            PatchImm32(0x5F3304, 0x1C200, size, "bone pool size");
            PatchImm32(0x52C385, 0x1C200, size, "bone pool cap");
            PatchImm32(0x52C4E1, 0x1C1FF, size - 1, "bone pool top");
            PatchImm32(0x676BE8, 0x1C1FF, size - 1, "bone pool top (initial)");
            Log("bone matrix pool: %d matrices per frame (retail 800)", n);
        } else Log("bone matrix pool: unexpected bytes - not patched");
    }
}

// v0.31: "Extended Cut" as a 4th entry of the game's Options list (Controls / Game Settings / Audio/Video).
// The list = 3 text pointers at 0x74BA84 (filled by the static initializer 0x5F01B0 from the string table) given
// to the list builder 0x48D3F0 by the initializer 0x5F0240 (push items, push 3). Another menu's data follows at
// 0x74BA90, so the list moves into the plugin: all 7 references are redirected, the count becomes 4 and the
// paper panel (0x5F0260, height 0x4B = 3 rows of 0x14 + 15) one row taller. Must run before the initializers.
// each entry points at a string-table slot that holds the text pointer (v0.31 crash: text given directly)
const char* g_optText = "Extended Menu";   // v0.32.2: the entry is "Extended Menu"; "Extended Cut" is a tab
// v0.32.3: the menu title bar ("OPTIONS") is drawn by the menu manager at 0x48B6EC with the title font through
// 0x518800 (cdecl: y, x 30, scale 1.2f, 1.2f, text, font, sx, sy) - not the hooked text function. While the menu
// is open from Options, that one call shows "Extended Menu" instead of "Options".
typedef int(__cdecl* TitleText_t)(int, int, DWORD, DWORD, const char*, int, DWORD, DWORD);
// v0.68: achievement pop-up - bottom centre, 5 s each: "ACHIEVEMENT UNLOCKED  (5)" / title / description, white text
// with a dark shadow. Drawn from the HUD (levels) and from the title-text draw (menus, e.g. the debriefing).
static DWORD g_achDrawFrame = 0;
static void AchFrame()
{
    AchTick();
    if (!g_achOn) return;
    DWORD now = GetTickCount();
    if (g_achSummary > 0 && g_achShowing < 0 && g_achQN == 0 && g_achShowAt == 0) { g_achShowing = -2; g_achShowAt = now; }
    if (g_achShowing == -1 && g_achQN > 0) {
        g_achShowing = g_achQueue[0];
        for (int i = 1; i < g_achQN; ++i) g_achQueue[i - 1] = g_achQueue[i];
        --g_achQN; g_achShowAt = now;
        MenuSound(0x73D6BC);
    }
    if (g_achShowing == -1) return;
    if (now - g_achShowAt > 5000) { if (g_achShowing == -2) g_achSummary = 0; g_achShowing = -1; g_achShowAt = 0; return; }
    if (now - g_achDrawFrame < 8) return;                 // once per frame (the title hook can run a few times)
    g_achDrawFrame = now;
    DWORD sx, sy;
    if (!PickScale(&sx, &sy)) return;
    static const DWORD glob[3] = { 0x676054, 0x67604C, 0x676050 };   // interface, title, hud
    int font = -1;
    for (int k : { 0, 2, 1 }) { int f = *(volatile int*)glob[k]; if (f >= 0 && FontSeen(f)) { font = f; break; } }
    if (font < 0) return;
    int saveFont = g_drawFont; DWORD saveSx = g_drawSx, saveSy = g_drawSy, saveCol = *(volatile DWORD*)0x91327C;
    g_drawFont = font; g_drawSx = sx; g_drawSy = sy;
    int W = *(volatile int*)0x913250, H = *(volatile int*)0x913254;
    int fh = ((int (__cdecl*)(int))0x5185B0)(font); if (fh <= 4 || fh > 200) fh = 20;
    char l1[96], l2[160], l3[200];
    if (g_achShowing == -2) {
        snprintf(l1, sizeof(l1), "ACHIEVEMENTS"); snprintf(l2, sizeof(l2), "%d unlocked from your earlier progress", g_achSummary);
        snprintf(l3, sizeof(l3), "All of them: Extended Menu, Achievements page");
    } else {
        const AchDef& a = kAch[g_achShowing];
        snprintf(l1, sizeof(l1), "ACHIEVEMENT UNLOCKED  (%d)", a.points);
        snprintf(l2, sizeof(l2), "%s", a.title); snprintf(l3, sizeof(l3), "%s", a.desc);
    }
    const char* ls[3] = { l1, l2, l3 };
    int y = H - fh * 5;
    for (int i = 0; i < 3; ++i) {
        int w = 0, h = 0;
        ((void (__cdecl*)(int*, int*, const char*, int, int))0x5185E0)(&w, &h, ls[i], -1, font);
        int x = (W - w) / 2; if (x < 4) x = 4;
        EnhText(x + 2, y + 2, ls[i], 0x000000);
        EnhText(x, y, ls[i], i == 0 ? 0x30B0F0 : 0xFFFFFF);   // first line gold (0xBBGGRR)
        y += fh + fh / 4;
    }
    g_drawFont = saveFont; g_drawSx = saveSx; g_drawSy = saveSy; *(volatile DWORD*)0x91327C = saveCol;
}
static int __cdecl Hook_TitleText(int a, int b, DWORD c, DWORD d, const char* text, int font, DWORD sx, DWORD sy)
{
    if (g_enhOpen && g_enhFromOptions && text) {
        __try { if (!_stricmp(text, "Options")) text = "Extended Menu"; } __except (1) {}
    }
    if (g_scoreHudOn) return 0;   // v0.34.1: the scaled combo of the HUD score (0x46B743) - 2004 display draws its own
    int r = ((TitleText_t)0x518800)(a, b, c, d, text, font, sx, sy);
    __try { AchFrame(); } __except (1) {}   // v0.68: achievements in menus
    return r;
}
static const void* g_optItems[4] = { nullptr, nullptr, nullptr, &g_optText };
static bool PatchOptionsList()
{
    struct Ref { DWORD at, was; int slot; };
    static const Ref refs[7] = { { 0x5F01BE, 0x74BA84, 0 }, { 0x5F01DB, 0x74BA84, 0 }, { 0x5F0245, 0x74BA84, 0 },
                                 { 0x5F01ED, 0x74BA88, 1 }, { 0x5F020A, 0x74BA88, 1 },
                                 { 0x5F021C, 0x74BA8C, 2 }, { 0x5F0238, 0x74BA8C, 2 } };
    for (auto& r : refs) if (*(DWORD*)r.at != r.was) { Log("options: unexpected bytes at %08X - entry not added", r.at); return false; }
    if (*(WORD*)0x5F0249 != 0x036A || *(WORD*)0x5F02AF != 0x4B6A) { Log("options: count / height not as expected - entry not added"); return false; }
    DWORD old;
    VirtualProtect((void*)0x5F01B0, 0x110, PAGE_EXECUTE_READWRITE, &old);
    for (auto& r : refs) *(DWORD*)r.at = (DWORD)&g_optItems[r.slot];
    *(BYTE*)0x5F024A = 4;           // 4 entries
    *(BYTE*)0x5F02B0 = 0x4B + 0x14; // panel one row taller
    VirtualProtect((void*)0x5F01B0, 0x110, old, &old);
    Log("options: \"Extended Menu\" entry added to the Options list");
    return true;
}
typedef int(__thiscall* MenuSel_t)(void* self);
static void EnhOpen();
static int __fastcall Hook_OptionsSel(void* self, void*)
{
    int r = ((MenuSel_t)0x478F50)(self);
    Log("options: entry %d picked (list count %d)", r, *(volatile int*)(0x74B528 + 0x168));
    if (r == 3) {                   // our entry: the game's switch (0 / 1 / 2) does nothing for -1
        g_enhFromOptions = true;
        g_kbUsed = !g_pad;                          // v1.48: no controller = the hints show keys
        *(volatile int*)(0x74B938 + 0x60) = -1;   // v0.31.4: no selection bar on the hidden Options list
        EnhOpen();
        return -1;
    }
    return r;
}

// ---------------------------------------------------------------- hang reporter (v0.50.4, bug hunt A3)
// pun.exe ends 227 errors with "jmp $" (EB FE): the game freezes on purpose and the message it wrote to 0xBC5538 is
// never shown. A watcher thread samples the game thread every 2 s; on a spin it writes the place + message to
// ExtendedCut_hang.log. For the first 3 minutes it also writes where the game thread is every 10 s (finds any other
// loading hang). Own file = no clash with the game thread's Log().
static DWORD WINAPI HangWatch(LPVOID h)
{
    char path[MAX_PATH]; snprintf(path, sizeof(path), "%s\\ExtendedCut_hang.log", g_dir);
    FILE* f = fopen(path, "w");
    if (!f) return 0;
    fprintf(f, "Extended Cut hang reporter - game thread samples (EIP = where the game is)\n"); fflush(f);
    DWORD lastEip = 0, t0 = GetTickCount(); int same = 0, tick = 0; bool reported = false;
    for (;;) {
        Sleep(2000); ++tick;
        CONTEXT c = {}; c.ContextFlags = CONTEXT_CONTROL;
        if (SuspendThread((HANDLE)h) == (DWORD)-1) continue;
        BOOL ok = GetThreadContext((HANDLE)h, &c); ResumeThread((HANDLE)h);
        if (!ok) continue;
        bool spin = false; __try { spin = *(WORD*)c.Eip == 0xFEEB; } __except (1) {}
        same = (spin && c.Eip == lastEip) ? same + 1 : 0; lastEip = c.Eip;
        DWORD sec = (GetTickCount() - t0) / 1000;
        if (same == 1 && !reported) {
            char m[256] = ""; __try { strncpy(m, (char*)0xBC5538, 255); } __except (1) {}
            for (char* p = m; *p; ++p) if (*p == '\n' || *p == '\r') *p = ' ';
            fprintf(f, "%5lus HANG: the game stopped itself at %08lX. Its message: \"%s\"\n", sec, c.Eip, m); fflush(f);
            reported = true;
        }
        if (sec < 180 && tick % 5 == 0) { fprintf(f, "%5lus game thread at %08lX\n", sec, c.Eip); fflush(f); }
    }
}

// ---------------------------------------------------------------- entry
BOOL APIENTRY DllMain(HMODULE mod, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(mod);
        {   // v0.61: only one copy per game run (scripts\ and scripts\Extended Cut\ both loaded by a newer ASI Loader
            // would hook everything twice). The second copy stays loaded but does nothing.
            char name[64]; snprintf(name, sizeof(name), "ExtendedCut_once_%lu", GetCurrentProcessId());
            HANDLE once = CreateMutexA(nullptr, FALSE, name);
            if (once && GetLastError() == ERROR_ALREADY_EXISTS) { CloseHandle(once); return TRUE; }
        }
        GetModuleFileNameA(mod, g_dir, MAX_PATH);
        if (char* s = strrchr(g_dir, '\\')) *s = 0;
        char logPath[MAX_PATH]; snprintf(logPath, sizeof(logPath), "%s\\ExtendedCut.log", g_dir);
        g_log = fopen(logPath, "w");
        Log("The Punisher: Extended Cut v1.171%s loading (%s)", kBuildKind, g_dir);
        {   // v0.50.4: hang reporter (needs a real handle of this = the game's main thread)
            HANDLE h = nullptr;
            if (DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &h,
                                THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0))
                CreateThread(nullptr, 0, HangWatch, h, 0, nullptr);
        }
        {   // v0.85 (user: clean up the Deck's game + launcher folders): a list of every file with size and date, written
            // in the background to ExtendedCut_files.txt (this folder syncs back to the laptop). [Developer] FileList.
            char ini[MAX_PATH]; snprintf(ini, sizeof(ini), "%s\\ExtendedCut.ini", g_dir);
#ifdef EC_RELEASE
            int want = GetPrivateProfileIntA("Developer", "FileList", 0, ini);
#else
            int want = GetPrivateProfileIntA("Developer", "FileList", 1, ini);
#endif
            if (want) CreateThread(nullptr, 0, FileInventory, nullptr, 0, nullptr);
        }
        {   // v0.50.2: every address in this plugin is for the US 1.0 pun.exe without copy protection (2 605 056 bytes,
            // timestamp 0x41C1F8A3, 4 sections). The disc exe (copy protected, 7 sections) and the UK / European exe
            // differ -> stay off instead of writing into the wrong places.
            BYTE* base = (BYTE*)GetModuleHandleA(NULL);
            auto* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
            DWORD ts = nt->FileHeader.TimeDateStamp; WORD ns = nt->FileHeader.NumberOfSections;
            IMAGE_SECTION_HEADER* sh = IMAGE_FIRST_SECTION(nt);
            bool known = true;                 // .decals = section added by the old Extended Cut exe patch (Deck)
            for (WORD i = 0; i < ns; ++i) {
                char nm[9] = {}; memcpy(nm, sh[i].Name, 8);
                if (strcmp(nm, ".text") && strcmp(nm, ".rdata") && strcmp(nm, ".data") && strcmp(nm, ".rsrc") && strcmp(nm, ".decals"))
                    known = false;
            }
            if (ts != 0x41C1F8A3 || !known) {
                Log("pun.exe not supported (timestamp %08X, %u sections). Needed: US 1.0 pun.exe without copy protection, "
                    "2 605 056 bytes (the one in The Punisher Gore Patch 3.7 US). Extended Cut stays off.", ts, ns);
                CreateThread(NULL, 0, [](LPVOID) -> DWORD {
                    MessageBoxA(NULL, "This pun.exe is not supported, so Extended Cut stays off.\n\n"
                                      "Extended Cut needs the US pun.exe without copy protection (2 605 056 bytes),\n"
                                      "for example the one in The Punisher Gore Patch 3.7 (US).",
                                "The Punisher: Extended Cut", MB_OK | MB_ICONWARNING | MB_TOPMOST);
                    return 0; }, NULL, 0, NULL);
                return TRUE;
            }
        }
        {   // v0.61: a fresh install has only ExtendedCut_defaults.ini -> without ExtendedCut.ini every button read as
            // "Nothing" (tester report Nov 14). Make it from the defaults before anything reads it. (An old
            // PunisherPad.ini is left to the copy further down.)
            char ini[MAX_PATH], def[MAX_PATH], exe1[MAX_PATH], pp[2][MAX_PATH];
            snprintf(ini, MAX_PATH, "%s\\ExtendedCut.ini", g_dir);
            snprintf(def, MAX_PATH, "%s\\ExtendedCut_defaults.ini", g_dir);
            GetModuleFileNameA(NULL, exe1, MAX_PATH); if (char* q = strrchr(exe1, '\\')) *q = 0;
            snprintf(pp[0], MAX_PATH, "%s\\PunisherPad.ini", g_dir);
            snprintf(pp[1], MAX_PATH, "%s\\scripts\\Punisher Pad\\PunisherPad.ini", exe1);
            bool oldPad = GetFileAttributesA(pp[0]) != INVALID_FILE_ATTRIBUTES || GetFileAttributesA(pp[1]) != INVALID_FILE_ATTRIBUTES;
            if (GetFileAttributesA(ini) == INVALID_FILE_ATTRIBUTES && !oldPad) {
                if (CopyFileA(def, ini, TRUE)) Log("settings: no ExtendedCut.ini yet - made from ExtendedCut_defaults.ini");
                else Log("settings: NO ExtendedCut.ini and no ExtendedCut_defaults.ini next to the plugin - buttons are not set (%s)", g_dir);
            }
        }
        {   // v0.29.2: must run first, before pun.exe creates its animation pool
            char ini0[MAX_PATH]; snprintf(ini0, sizeof(ini0), "%s\\ExtendedCut.ini", g_dir);
            PatchAnimPool(ini0);
            PatchLevelPools(ini0);   // v0.58
            PatchRetailFixes(ini0);  // v0.59
            InstallBeta(ini0);
            if (FusionFixPresent()) Log("options: Fusion Fix found - its own Options entry stays; Extended Menu opens from the pause screen (Y)");
            else if (PatchOptionsList()) {
                g_optAdded = true;
                PatchCall(0x4870AF, (void*)Hook_OptionsSel, 0x478F50);
                PatchCall(0x477D68, (void*)Hook_TableOpen, 0x526F90);   // gui.tbl
                for (DWORD site : { 0x48B6ECu, 0x464233u, 0x464446u, 0x46B743u })    // v0.32.4: all title-font calls
                    PatchCall(site, (void*)Hook_TitleText, 0x518800);
            }
        }
        // v0.27: renamed from PunisherPad. Your old settings come along once (the old files are left as they are).
        {
            const char* pairs[2][2] = { { "PunisherPad.ini", "ExtendedCut.ini" }, { "PunisherPad_defaults.ini", "ExtendedCut_defaults.ini" } };
            char exe0[MAX_PATH]; GetModuleFileNameA(NULL, exe0, MAX_PATH); if (char* q = strrchr(exe0, '\\')) *q = 0;
            for (auto& pr : pairs) {
                char n[MAX_PATH]; snprintf(n, MAX_PATH, "%s\\%s", g_dir, pr[1]);
                if (GetFileAttributesA(n) != INVALID_FILE_ATTRIBUTES) continue;
                char o[2][MAX_PATH];                       // next to this plugin, or in the old "scripts\Punisher Pad" folder
                snprintf(o[0], MAX_PATH, "%s\\%s", g_dir, pr[0]); snprintf(o[1], MAX_PATH, "%s\\scripts\\Punisher Pad\\%s", exe0, pr[0]);
                for (auto& src : o)
                    if (GetFileAttributesA(src) != INVALID_FILE_ATTRIBUTES && CopyFileA(src, n, TRUE)) { Log("settings: %s copied from your old %s", pr[1], src); break; }
            }
        }
        // the old PunisherPad.asi must not run as well (every hook would be installed twice). The ASI loader may load
        // this plugin first, so look for the old FILE: next to this plugin, in the scripts folder, in "scripts\Punisher Pad".
        {
            char exe[MAX_PATH]; GetModuleFileNameA(NULL, exe, MAX_PATH); if (char* q = strrchr(exe, '\\')) *q = 0;
            char c[4][MAX_PATH]; int nc = 0; bool old = false;
            snprintf(c[nc++], MAX_PATH, "%s\\PunisherPad.asi", g_dir);
            snprintf(c[nc++], MAX_PATH, "%s\\scripts\\PunisherPad.asi", exe);
            snprintf(c[nc++], MAX_PATH, "%s\\scripts\\Punisher Pad\\PunisherPad.asi", exe);
            snprintf(c[nc++], MAX_PATH, "%s\\PunisherPad.asi", exe);
            for (int i = 0; i < nc; ++i) if (GetFileAttributesA(c[i]) != INVALID_FILE_ATTRIBUTES) { old = true; Log("old plugin found: %s", c[i]); }
            if (old || GetModuleHandleA("PunisherPad.asi")) {
                Log("Remove PunisherPad.asi (Extended Cut replaces it). Extended Cut stays off this time.");
                CreateThread(NULL, 0, [](LPVOID) -> DWORD {          // a message box is not safe while the plugin is loading
                    MessageBoxA(NULL, "The old PunisherPad.asi is still in the game's scripts folder.\n\n"
                                      "Remove it (Extended Cut replaces it), then start the game again.\nExtended Cut stays off this time.",
                                "The Punisher: Extended Cut", MB_OK | MB_ICONWARNING | MB_TOPMOST);
                    return 0; }, NULL, 0, NULL);
                return TRUE;
            }
        }
        QueryPerformanceFrequency(&g_qpf); QueryPerformanceCounter(&g_lastUpdate);
        LoadConfig();
        bool b = PatchImport("DINPUT8.dll", "DirectInput8Create", (void*)Hook_DI8Create, (void**)&o_DI8Create);
        Log("DirectInput hook %s", b ? "ok" : "FAILED");
        SetUnhandledExceptionFilter(CrashFilter);
        InstallMenuHook();
        InstallStickHook();
        char ini[MAX_PATH]; snprintf(ini, sizeof(ini), "%s\\ExtendedCut.ini", g_dir);
        g_decalDiag = GetPrivateProfileIntA("Settings", "DecalDiagnostics", 0, ini) != 0;
        g_decalLayers = (int)GetPrivateProfileIntA("Settings", "DecalLayers", 2, ini);
        if (g_decalLayers < 1) g_decalLayers = 1; if (g_decalLayers > 4) g_decalLayers = 4;
        InstallDecalDiag();   // decal wrappers (layers + optional logging)
        InstallGore(ini);     // v0.44: Exploding heads, Blood on clothes, Bullet hit blood ([Gore])
#ifndef EC_RELEASE
        InstallTablesSwitch(ini);   // v1.40: preset tables (retail / uncut / ours) - before the game opens tables.vpp (v1.42: not in the release yet)
#endif
        InstallPromptHook();  // v0.10: controller icons in the hint text
        InstallChoiceStick(); // v0.10: stick picture on the interrogation choice
        InstallConsoleStick(); // v0.28: console-style interrogation stick
        InstallPopupAndFooter(); // v0.12: A/B in pop-up boxes, A/B icons in menu footers
        InstallComboHud();       // v0.34: optional 2004 TOTAL / COMBO / BODY COUNT score display
        InstallShapeGuard();     // v0.38.2: zoo crash 0x5792F3 guard
        InstallInterrogationNullGuard();   // v1.161: Grand Nixon crash 0x4D8E97
        InstallWeaponMods();     // v0.35: switch weapon add-ons on / off, M16 launcher HUD icon
        InstallWindowedAndWhispers(ini);   // v0.51: [Display] Windowed, [Beta] FlashbackWhispers
        GunWallInstall(ini);               // v1.118: [Gore] GunfireWallBlood
        InstallAlwaysFlashbacks(ini);      // v0.58: [Beta] AlwaysFlashbacks
        InstallOutfit();                   // v1.10: [Costume] Outfit / PcSkin
        InstallCostumeLoader(ini);         // v1.12: [Costume] Costume (Costumes\<name>\*.dds)
        PatchCall(0x46796A, (void*)Hook_Token, 0x4670C0);   // v0.13: tutorial texts for the pad
        PatchCall(0x4683C3, (void*)Hook_ExpandText, 0x4678E0); // v0.13.1: no quotes around icons
        PatchCall(0x467C04, (void*)Hook_ExpandText, 0x4678E0);
        PatchCall(0x48488E, (void*)Hook_ExpandText, 0x4678E0);
        PatchCall(0x4C3489, (void*)Hook_ExpandText, 0x4678E0);
        InstallRumble();      // v0.14: rumble (your shots per weapon, camera shakes)
        PatchCall(0x406C9E, (void*)Wrap_CameraUpdate, 0x406A50);   // v0.49.3: photo camera after every camera mode
        PatchCall(0x45E080, (void*)Hook_SimPaused, 0x461CC0);      // v1.64: photo mode true freeze
        InstallHudScale();     // v0.42: HUD size (after every other picture hook, so those keep their call sites)
        InstallEnhancements(); // v0.20: in-game enhancements menu (pause screen)
        Log("decal layers %d, decal logging %s", g_decalLayers, g_decalDiag ? "on" : "off");
    }
    return TRUE;
}

// v0.85: file inventory for the folder clean-up - the game folder and the Costume Launcher folder next to it
static void InvWalk(FILE* f, const char* root, const char* rel, int depth, int* n)
{
    if (depth > 12 || *n > 60000) return;
    char pat[MAX_PATH * 2]; snprintf(pat, sizeof(pat), "%s%s%s\\*", root, *rel ? "\\" : "", rel);
    WIN32_FIND_DATAA d; HANDLE h = FindFirstFileA(pat, &d);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!strcmp(d.cFileName, ".") || !strcmp(d.cFileName, "..")) continue;
        char sub[MAX_PATH * 2]; snprintf(sub, sizeof(sub), "%s%s%s", rel, *rel ? "\\" : "", d.cFileName);
        SYSTEMTIME st; FileTimeToSystemTime(&d.ftLastWriteTime, &st);
        if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            fprintf(f, "D\t%s\n", sub);
            InvWalk(f, root, sub, depth + 1, n);
        } else {
            unsigned long long sz = ((unsigned long long)d.nFileSizeHigh << 32) | d.nFileSizeLow;
            fprintf(f, "F\t%s\t%llu\t%04d-%02d-%02d %02d:%02d\n", sub, sz, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
        }
        ++*n;
    } while (FindNextFileA(h, &d));
    FindClose(h);
}
static DWORD WINAPI FileInventory(LPVOID)
{
    Sleep(15000);                                        // after the game has started up
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    char game[MAX_PATH]; GetModuleFileNameA(NULL, game, MAX_PATH);
    if (char* s = strrchr(game, '\\')) *s = 0;
    char parent[MAX_PATH]; strcpy_s(parent, game);
    if (char* s = strrchr(parent, '\\')) *s = 0;
    char out[MAX_PATH], tmp[MAX_PATH];
    snprintf(out, sizeof(out), "%s\\ExtendedCut_files.txt", g_dir); snprintf(tmp, sizeof(tmp), "%s.tmp", out);
    FILE* f = nullptr; if (fopen_s(&f, tmp, "w") || !f) return 0;
    int n = 0;
    fprintf(f, "# Extended Cut file list - game folder: %s\n", game);
    fprintf(f, "ROOT\tgame\n"); InvWalk(f, game, "", 0, &n);
    WIN32_FIND_DATAA d; char pat[MAX_PATH]; snprintf(pat, sizeof(pat), "%s\\*", parent);
    HANDLE h = FindFirstFileA(pat, &d);                  // launcher folder(s) next to the game: "...Launcher..."
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !strstr(d.cFileName, "Launcher")) continue;
            char root[MAX_PATH]; snprintf(root, sizeof(root), "%s\\%s", parent, d.cFileName);
            fprintf(f, "ROOT\tlauncher\t%s\n", d.cFileName); InvWalk(f, root, "", 0, &n);
        } while (FindNextFileA(h, &d));
        FindClose(h);
    }
    fprintf(f, "# %d entries\n", n);
    fclose(f);
    DeleteFileA(out); MoveFileA(tmp, out);
    Log("file list: %d entries written to ExtendedCut_files.txt (game folder + launcher folder)", n);
    return 0;
}
