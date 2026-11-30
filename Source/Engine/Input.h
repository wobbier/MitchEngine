#pragma once
#include "Math/Vector2.h"
#include <SDL_mouse.h>
#include <SDL_scancode.h>
#include "Events/EventReceiver.h"
#include "Input/InputActions.h"
#include "Input/InputPlayers.h"
#include "Input/InputTypes.h"
#include "Pointers.h"
#include <array>
#include <bitset>
#include <chrono>

class IWindow;
class InputActionsResource;
class Path;

class MouseScrollEvent
    : public Event<MouseScrollEvent>
{
public:
    MouseScrollEvent() = default;

    MouseScrollEvent( float x, float y )
        : Event()
        , Scroll( x, y )
    {
    }

    Vector2 Scroll;
};

enum class KeyState : uint32_t
{
    None = 0,
    Pressed,
    Held,
    Released
};

class KeyPressEvent
    : public Event<KeyPressEvent>
{
public:
    KeyPressEvent() = default;

    KeyPressEvent( uint32_t inKey, KeyState inState )
        : Event()
        , Key( inKey )
        , State( inState )
    {
    }
    uint32_t Key;
    KeyState State;
};

enum class MouseButton : uint32_t
{
    Left = SDL_BUTTON_LEFT,
    Middle = SDL_BUTTON_MIDDLE,
    Right = SDL_BUTTON_RIGHT,
    X1 = SDL_BUTTON_X1,
    X2 = SDL_BUTTON_X2
};

enum class KeyCode : uint32_t
{
    Unknown = SDL_SCANCODE_UNKNOWN,

    /**
     *  \name Usage page 0x07
     *
     *  These values are from usage page 0x07 (USB keyboard page).
     */
    /* @{ */

    A = SDL_SCANCODE_A,
    B = SDL_SCANCODE_B,
    C = SDL_SCANCODE_C,
    D = SDL_SCANCODE_D,
    E = SDL_SCANCODE_E,
    F = SDL_SCANCODE_F,
    G = SDL_SCANCODE_G,
    H = SDL_SCANCODE_H,
    I = SDL_SCANCODE_I,
    J = SDL_SCANCODE_J,
    K = SDL_SCANCODE_K,
    L = SDL_SCANCODE_L,
    M = SDL_SCANCODE_M,
    N = SDL_SCANCODE_N,
    O = SDL_SCANCODE_O,
    P = SDL_SCANCODE_P,
    Q = SDL_SCANCODE_Q,
    R = SDL_SCANCODE_R,
    S = SDL_SCANCODE_S,
    T = SDL_SCANCODE_T,
    U = SDL_SCANCODE_U,
    V = SDL_SCANCODE_V,
    W = SDL_SCANCODE_W,
    X = SDL_SCANCODE_X,
    Y = SDL_SCANCODE_Y,
    Z = SDL_SCANCODE_Z,

    Num1 = SDL_SCANCODE_1,
    Num2 = SDL_SCANCODE_2,
    Num3 = SDL_SCANCODE_3,
    Num4 = SDL_SCANCODE_4,
    Num5 = SDL_SCANCODE_5,
    Num6 = SDL_SCANCODE_6,
    Num7 = SDL_SCANCODE_7,
    Num8 = SDL_SCANCODE_8,
    Num9 = SDL_SCANCODE_9,
    Num0 = SDL_SCANCODE_0,

    Enter = SDL_SCANCODE_RETURN,
    Escape = SDL_SCANCODE_ESCAPE,
    Backspace = SDL_SCANCODE_BACKSPACE,
    Tab = SDL_SCANCODE_TAB,
    Space = SDL_SCANCODE_SPACE,

    Minus = SDL_SCANCODE_MINUS,
    Equals = SDL_SCANCODE_EQUALS,
    LeftBracket = SDL_SCANCODE_LEFTBRACKET,
    RightBracket = SDL_SCANCODE_RIGHTBRACKET,
    Backslash = SDL_SCANCODE_BACKSLASH, /**< Located at the lower left of the return
                                  *   key on ISO keyboards and at the right end
                                  *   of the QWERTY row on ANSI keyboards.
                                  *   Produces REVERSE SOLIDUS (backslash) and
                                  *   VERTICAL LINE in a US layout, REVERSE
                                  *   SOLIDUS and VERTICAL LINE in a UK Mac
                                  *   layout, NUMBER SIGN and TILDE in a UK
                                  *   Windows layout, DOLLAR SIGN and POUND SIGN
                                  *   in a Swiss German layout, NUMBER SIGN and
                                  *   APOSTROPHE in a German layout, GRAVE
                                  *   ACCENT and POUND SIGN in a French Mac
                                  *   layout, and ASTERISK and MICRO SIGN in a
                                  *   French Windows layout.
                                  */
    NonUSHash = SDL_SCANCODE_NONUSHASH, /**< ISO USB keyboards actually use this code
                                  *   instead of 49 for the same key, but all
                                  *   OSes I've seen treat the two codes
                                  *   identically. So, as an implementor, unless
                                  *   your keyboard generates both of those
                                  *   codes and your OS treats them differently,
                                  *   you should generate SDL_SCANCODE_BACKSLASH
                                  *   instead of this code. As a user, you
                                  *   should not rely on this code because SDL
                                  *   will never generate it with most (all?)
                                  *   keyboards.
                                  */
    SemiColon = SDL_SCANCODE_SEMICOLON,
    Apostrophe = SDL_SCANCODE_APOSTROPHE,
    Tilde = SDL_SCANCODE_GRAVE, /**< Located in the top left corner (on both ANSI
                              *   and ISO keyboards). Produces GRAVE ACCENT and
                              *   TILDE in a US Windows layout and in US and UK
                              *   Mac layouts on ANSI keyboards, GRAVE ACCENT
                              *   and NOT SIGN in a UK Windows layout, SECTION
                              *   SIGN and PLUS-MINUS SIGN in US and UK Mac
                              *   layouts on ISO keyboards, SECTION SIGN and
                              *   DEGREE SIGN in a Swiss German layout (Mac:
                              *   only on ISO keyboards), CIRCUMFLEX ACCENT and
                              *   DEGREE SIGN in a German layout (Mac: only on
                              *   ISO keyboards), SUPERSCRIPT TWO and TILDE in a
                              *   French Windows layout, COMMERCIAL AT and
                              *   NUMBER SIGN in a French Mac layout on ISO
                              *   keyboards, and LESS-THAN SIGN and GREATER-THAN
                              *   SIGN in a Swiss German, German, or French Mac
                              *   layout on ANSI keyboards.
                              */
    SDL_SCANCODE_COMMA = 54,
    SDL_SCANCODE_PERIOD = 55,
    SDL_SCANCODE_SLASH = 56,

    SDL_SCANCODE_CAPSLOCK = 57,

    F1 = SDL_SCANCODE_F1,
    F2 = SDL_SCANCODE_F2,
    F3 = SDL_SCANCODE_F3,
    F4 = SDL_SCANCODE_F4,
    F5 = SDL_SCANCODE_F5,
    F6 = SDL_SCANCODE_F6,
    F7 = SDL_SCANCODE_F7,
    F8 = SDL_SCANCODE_F8,
    F9 = SDL_SCANCODE_F9,
    F10 = SDL_SCANCODE_F10,
    F11 = SDL_SCANCODE_F11,
    F12 = SDL_SCANCODE_F12,

    SDL_SCANCODE_PRINTSCREEN = 70,
    SDL_SCANCODE_SCROLLLOCK = 71,
    SDL_SCANCODE_PAUSE = 72,
    SDL_SCANCODE_INSERT = 73, /**< insert on PC, help on some Mac keyboards (but
                                   does send code 73, not 117) */
    SDL_SCANCODE_HOME = 74,
    SDL_SCANCODE_PAGEUP = 75,
    Delete = SDL_SCANCODE_DELETE,
    SDL_SCANCODE_END = 77,
    SDL_SCANCODE_PAGEDOWN = 78,
    SDL_SCANCODE_RIGHT = 79,
    SDL_SCANCODE_LEFT = 80,
    SDL_SCANCODE_DOWN = 81,
    SDL_SCANCODE_UP = 82,

    SDL_SCANCODE_NUMLOCKCLEAR = 83, /**< num lock on PC, clear on Mac keyboards
                                     */
    SDL_SCANCODE_KP_DIVIDE = 84,
    SDL_SCANCODE_KP_MULTIPLY = 85,
    SDL_SCANCODE_KP_MINUS = 86,
    SDL_SCANCODE_KP_PLUS = 87,
    SDL_SCANCODE_KP_ENTER = 88,
    SDL_SCANCODE_KP_1 = 89,
    SDL_SCANCODE_KP_2 = 90,
    SDL_SCANCODE_KP_3 = 91,
    SDL_SCANCODE_KP_4 = 92,
    SDL_SCANCODE_KP_5 = 93,
    SDL_SCANCODE_KP_6 = 94,
    SDL_SCANCODE_KP_7 = 95,
    SDL_SCANCODE_KP_8 = 96,
    SDL_SCANCODE_KP_9 = 97,
    SDL_SCANCODE_KP_0 = 98,
    SDL_SCANCODE_KP_PERIOD = 99,

    SDL_SCANCODE_NONUSBACKSLASH = 100, /**< This is the additional key that ISO
                                        *   keyboards have over ANSI ones,
                                        *   located between left shift and Y.
                                        *   Produces GRAVE ACCENT and TILDE in a
                                        *   US or UK Mac layout, REVERSE SOLIDUS
                                        *   (backslash) and VERTICAL LINE in a
                                        *   US or UK Windows layout, and
                                        *   LESS-THAN SIGN and GREATER-THAN SIGN
                                        *   in a Swiss German, German, or French
                                        *   layout. */
    SDL_SCANCODE_APPLICATION = 101, /**< windows contextual menu, compose */
    SDL_SCANCODE_POWER = 102, /**< The USB document says this is a status flag,
                               *   not a physical key - but some Mac keyboards
                               *   do have a power key. */
    SDL_SCANCODE_KP_EQUALS = 103,
    SDL_SCANCODE_F13 = 104,
    SDL_SCANCODE_F14 = 105,
    SDL_SCANCODE_F15 = 106,
    SDL_SCANCODE_F16 = 107,
    SDL_SCANCODE_F17 = 108,
    SDL_SCANCODE_F18 = 109,
    SDL_SCANCODE_F19 = 110,
    SDL_SCANCODE_F20 = 111,
    SDL_SCANCODE_F21 = 112,
    SDL_SCANCODE_F22 = 113,
    SDL_SCANCODE_F23 = 114,
    SDL_SCANCODE_F24 = 115,
    SDL_SCANCODE_EXECUTE = 116,
    SDL_SCANCODE_HELP = 117,
    SDL_SCANCODE_MENU = 118,
    SDL_SCANCODE_SELECT = 119,
    SDL_SCANCODE_STOP = 120,
    SDL_SCANCODE_AGAIN = 121,   /**< redo */
    SDL_SCANCODE_UNDO = 122,
    SDL_SCANCODE_CUT = 123,
    SDL_SCANCODE_COPY = 124,
    SDL_SCANCODE_PASTE = 125,
    SDL_SCANCODE_FIND = 126,
    SDL_SCANCODE_MUTE = 127,
    SDL_SCANCODE_VOLUMEUP = 128,
    SDL_SCANCODE_VOLUMEDOWN = 129,
/* not sure whether there's a reason to enable these */
/*     SDL_SCANCODE_LOCKINGCAPSLOCK = 130,  */
/*     SDL_SCANCODE_LOCKINGNUMLOCK = 131, */
/*     SDL_SCANCODE_LOCKINGSCROLLLOCK = 132, */
SDL_SCANCODE_KP_COMMA = 133,
SDL_SCANCODE_KP_EQUALSAS400 = 134,

SDL_SCANCODE_INTERNATIONAL1 = 135, /**< used on Asian keyboards, see
                                        footnotes in USB doc */
    SDL_SCANCODE_INTERNATIONAL2 = 136,
    SDL_SCANCODE_INTERNATIONAL3 = 137, /**< Yen */
    SDL_SCANCODE_INTERNATIONAL4 = 138,
    SDL_SCANCODE_INTERNATIONAL5 = 139,
    SDL_SCANCODE_INTERNATIONAL6 = 140,
    SDL_SCANCODE_INTERNATIONAL7 = 141,
    SDL_SCANCODE_INTERNATIONAL8 = 142,
    SDL_SCANCODE_INTERNATIONAL9 = 143,
    SDL_SCANCODE_LANG1 = 144, /**< Hangul/English toggle */
    SDL_SCANCODE_LANG2 = 145, /**< Hanja conversion */
    SDL_SCANCODE_LANG3 = 146, /**< Katakana */
    SDL_SCANCODE_LANG4 = 147, /**< Hiragana */
    SDL_SCANCODE_LANG5 = 148, /**< Zenkaku/Hankaku */
    SDL_SCANCODE_LANG6 = 149, /**< reserved */
    SDL_SCANCODE_LANG7 = 150, /**< reserved */
    SDL_SCANCODE_LANG8 = 151, /**< reserved */
    SDL_SCANCODE_LANG9 = 152, /**< reserved */

    SDL_SCANCODE_ALTERASE = 153, /**< Erase-Eaze */
    SDL_SCANCODE_SYSREQ = 154,
    SDL_SCANCODE_CANCEL = 155,
    SDL_SCANCODE_CLEAR = 156,
    SDL_SCANCODE_PRIOR = 157,
    SDL_SCANCODE_RETURN2 = 158,
    SDL_SCANCODE_SEPARATOR = 159,
    SDL_SCANCODE_OUT = 160,
    SDL_SCANCODE_OPER = 161,
    SDL_SCANCODE_CLEARAGAIN = 162,
    SDL_SCANCODE_CRSEL = 163,
    SDL_SCANCODE_EXSEL = 164,

    SDL_SCANCODE_KP_00 = 176,
    SDL_SCANCODE_KP_000 = 177,
    SDL_SCANCODE_THOUSANDSSEPARATOR = 178,
    SDL_SCANCODE_DECIMALSEPARATOR = 179,
    SDL_SCANCODE_CURRENCYUNIT = 180,
    SDL_SCANCODE_CURRENCYSUBUNIT = 181,
    SDL_SCANCODE_KP_LEFTPAREN = 182,
    SDL_SCANCODE_KP_RIGHTPAREN = 183,
    SDL_SCANCODE_KP_LEFTBRACE = 184,
    SDL_SCANCODE_KP_RIGHTBRACE = 185,
    SDL_SCANCODE_KP_TAB = 186,
    SDL_SCANCODE_KP_BACKSPACE = 187,
    SDL_SCANCODE_KP_A = 188,
    SDL_SCANCODE_KP_B = 189,
    SDL_SCANCODE_KP_C = 190,
    SDL_SCANCODE_KP_D = 191,
    SDL_SCANCODE_KP_E = 192,
    SDL_SCANCODE_KP_F = 193,
    SDL_SCANCODE_KP_XOR = 194,
    SDL_SCANCODE_KP_POWER = 195,
    SDL_SCANCODE_KP_PERCENT = 196,
    SDL_SCANCODE_KP_LESS = 197,
    SDL_SCANCODE_KP_GREATER = 198,
    SDL_SCANCODE_KP_AMPERSAND = 199,
    SDL_SCANCODE_KP_DBLAMPERSAND = 200,
    SDL_SCANCODE_KP_VERTICALBAR = 201,
    SDL_SCANCODE_KP_DBLVERTICALBAR = 202,
    SDL_SCANCODE_KP_COLON = 203,
    SDL_SCANCODE_KP_HASH = 204,
    SDL_SCANCODE_KP_SPACE = 205,
    SDL_SCANCODE_KP_AT = 206,
    SDL_SCANCODE_KP_EXCLAM = 207,
    SDL_SCANCODE_KP_MEMSTORE = 208,
    SDL_SCANCODE_KP_MEMRECALL = 209,
    SDL_SCANCODE_KP_MEMCLEAR = 210,
    SDL_SCANCODE_KP_MEMADD = 211,
    SDL_SCANCODE_KP_MEMSUBTRACT = 212,
    SDL_SCANCODE_KP_MEMMULTIPLY = 213,
    SDL_SCANCODE_KP_MEMDIVIDE = 214,
    SDL_SCANCODE_KP_PLUSMINUS = 215,
    SDL_SCANCODE_KP_CLEAR = 216,
    SDL_SCANCODE_KP_CLEARENTRY = 217,
    SDL_SCANCODE_KP_BINARY = 218,
    SDL_SCANCODE_KP_OCTAL = 219,
    SDL_SCANCODE_KP_DECIMAL = 220,
    SDL_SCANCODE_KP_HEXADECIMAL = 221,

    LeftControl = 224,
    LeftShift = SDL_SCANCODE_LSHIFT,
    LeftAlt = SDL_SCANCODE_LALT, /**< alt, option */
    SDL_SCANCODE_LGUI = 227, /**< windows, command (apple), meta */
    RightControl = 228,
    RightShift = 229,
    RightAlt = SDL_SCANCODE_RALT, /**< alt gr, option */
    SDL_SCANCODE_RGUI = 231, /**< windows, command (apple), meta */

    SDL_SCANCODE_MODE = 257,    /**< I'm not sure if this is really not covered
                                 *   by any of the above, but since there's a
                                 *   special KMOD_MODE for it I'm adding it here
                                 */

    /* @} *//* Usage page 0x07 */

    /**
     *  \name Usage page 0x0C
     *
     *  These values are mapped from usage page 0x0C (USB consumer page).
     */
    /* @{ */

    SDL_SCANCODE_AUDIONEXT = 258,
    SDL_SCANCODE_AUDIOPREV = 259,
    SDL_SCANCODE_AUDIOSTOP = 260,
    SDL_SCANCODE_AUDIOPLAY = 261,
    SDL_SCANCODE_AUDIOMUTE = 262,
    SDL_SCANCODE_MEDIASELECT = 263,
    SDL_SCANCODE_WWW = 264,
    SDL_SCANCODE_MAIL = 265,
    SDL_SCANCODE_CALCULATOR = 266,
    SDL_SCANCODE_COMPUTER = 267,
    SDL_SCANCODE_AC_SEARCH = 268,
    SDL_SCANCODE_AC_HOME = 269,
    SDL_SCANCODE_AC_BACK = 270,
    SDL_SCANCODE_AC_FORWARD = 271,
    SDL_SCANCODE_AC_STOP = 272,
    SDL_SCANCODE_AC_REFRESH = 273,
    SDL_SCANCODE_AC_BOOKMARKS = 274,

    /* @} *//* Usage page 0x0C */

    /**
     *  \name Walther keys
     *
     *  These are values that Christian Walther added (for mac keyboard?).
     */
    /* @{ */

    SDL_SCANCODE_BRIGHTNESSDOWN = 275,
    SDL_SCANCODE_BRIGHTNESSUP = 276,
    SDL_SCANCODE_DISPLAYSWITCH = 277, /**< display mirroring/dual display
                                           switch, video mode switch */
    SDL_SCANCODE_KBDILLUMTOGGLE = 278,
    SDL_SCANCODE_KBDILLUMDOWN = 279,
    SDL_SCANCODE_KBDILLUMUP = 280,
    SDL_SCANCODE_EJECT = 281,
    SDL_SCANCODE_SLEEP = 282,

    SDL_SCANCODE_APP1 = 283,
    SDL_SCANCODE_APP2 = 284,

    /* @} *//* Walther keys */

    /**
     *  \name Usage page 0x0C (additional media keys)
     *
     *  These values are mapped from usage page 0x0C (USB consumer page).
     */
    /* @{ */

    SDL_SCANCODE_AUDIOREWIND = 285,
    SDL_SCANCODE_AUDIOFASTFORWARD = 286,

    /* @} *//* Usage page 0x0C (additional media keys) */

    /* Add any other keys here. */

    SDL_NUM_SCANCODES = 512 /**< not a key, just marks the number of scancodes
                                 for array bounds */
};

class Input
    : public EventReceiver
{
    friend class Window;
    friend class Engine;
    friend class Havana;
    friend class EditorApp;
public:
    Input();
    ~Input() = default;

    void Pause();
    void Resume();
    void Stop();
    // False while paused/stopped (e.g. the editor owns the keyboard instead of the game).
    bool IsCapturing() const { return CaptureInput; }

    // Mouse
    Vector2 GetMousePosition() const;
    Vector2 GetGlobalMousePosition() const;
    Vector2 GetRelativeMousePosition() const;
    void SetMousePosition( const Vector2& InPosition );
    Vector2 GetMouseOffset();
    Vector2 GetMouseScrollOffset();
    Vector2 GetMouseScrollDelta();

    const char* GetKeyCodeName( KeyCode inKey );

    // I hate this
    KeyCode GetLastKeyPressed();

    // The game asks for a locked cursor (C# Input.MouseCaptured). A new request (false -> true)
    // also takes back a cursor that Esc freed.
    void SetMouseCapture( bool Capture );
    bool IsMouseCaptured() const { return WantsToCaptureMouse; }
    // The cursor is locked now: this input has the keyboard and mouse, the game asked for the lock,
    // and Esc hasn't freed it since. Only a locked cursor is hidden, in relative mode and held in
    // its window; an unlocked one moves freely, in and out of the window.
    bool IsCursorLocked() const { return CaptureInput && WantsToCaptureMouse && !m_cursorFreed; }
    // This input holds the pointer in its window (SDL window grab) right now.
    bool IsCursorConfined() const { return m_cursorConfined; }
    void SetMouseOffset( const Vector2& InOffset );
    // Editor: where the Game View draws the game's image (ImGui's absolute coordinates, so an
    // undocked view works too), its drawn size, and game pixels per screen pixel on each axis.
    // The game's UI maps the mouse through it (ME-262).
    struct GameViewMapping
    {
        Vector2 ScreenPos;
        Vector2 DrawnSize;
        Vector2 Scale = Vector2( 1.f, 1.f );
        bool Valid = false;
    };
    void SetGameViewMapping( const GameViewMapping& InMapping ) { m_gameViewMapping = InMapping; }
    const GameViewMapping& GetGameViewMapping() const { return m_gameViewMapping; }
    // Editor automation: mouse buttons held as if pressed (SDL_BUTTON masks), on top of the real
    // ones, like the simulated keys.
    void SetSimulatedMouseButtons( uint32_t InMask ) { m_simulatedMouseButtons = InMask; }
    // Editor: a rectangle of a window (the Game View image, in window coordinates) that holds the
    // cursor while this input is capturing: the window grabs the pointer and a cursor that leaves
    // the rectangle is warped back to its edge. A mouse capture then hides the cursor and warps it
    // to the rectangle's centre each frame instead of using relative mode, which would lock it to
    // the whole editor window. Without a region, capture uses relative mode on the window.
    void SetCursorRegion( SDL_Window* InWindow, const Vector2& InMin, const Vector2& InSize );
    void ClearCursorRegion();

    bool IsMouseButtonDown( MouseButton mouseButton );
    bool WasMouseButtonPressed( MouseButton mouseButton );

    // Keyboard
    bool IsKeyDown( KeyCode key );
    bool WasKeyPressed( KeyCode key );
    bool WasKeyReleased( KeyCode key );
    KeyState GetKeyCodeState( KeyCode key );

    // Actions (Input/InputActions.h): named, rebindable controls grouped in contexts.
    const InputActionState& GetAction( const std::string& InName ) const;
    InputActionSystem& GetActions()
    {
        return m_actions;
    }
    // Plays the action map of a .inputactions asset, following its hot reloads.
    bool LoadActions( const Path& InPath );

    // Local multiplayer (Input/InputPlayers.h). Player 0 is the default (GetAction / GetActions):
    // the keyboard and mouse plus any pad no other player owns. Other players have their own copy
    // of the map and their own pad; EnableJoining adds them as pads press the join button.
    InputPlayers& GetPlayers()
    {
        return m_players;
    }
    const InputActionState& GetAction( int InPlayer, const std::string& InName ) const;
    // Rumbles a player's own pad (players without one: nothing).
    bool RumblePlayer( int InPlayer, float InLow, float InHigh, float InSeconds );

    // Gamepads, by slot (0..3; Input/Gamepads.h fires GamepadConnectionEvent on hotplug).
    int GetGamepadCount() const;
    bool IsGamepadConnected( int InSlot = 0 ) const;
    std::string GetGamepadName( int InSlot = 0 ) const;
    // What the pad is: a standard pad, or a guitar, drum kit, wheel... (GamepadKind).
    GamepadKind GetGamepadKind( int InSlot = 0 ) const;
    bool IsGamepadButtonDown( GamepadButton InButton, int InSlot = 0 ) const;
    bool WasGamepadButtonPressed( GamepadButton InButton, int InSlot = 0 ) const;
    bool WasGamepadButtonReleased( GamepadButton InButton, int InSlot = 0 ) const;
    // Sticks and triggers with the action map's deadzones (sticks +Y up, triggers 0..1).
    float GetGamepadAxis( GamepadAxis InAxis, int InSlot = 0 ) const;
    Vector2 GetGamepadStick( GamepadStick InStick, int InSlot = 0 ) const;
    // Low / high frequency motors 0..1 for InSeconds; false if the pad can't rumble.
    bool Rumble( float InLow, float InHigh, float InSeconds, int InSlot = 0 );

    // This frame's raw device snapshot (what actions read; empty while not capturing).
    const InputDeviceState& GetDeviceState() const
    {
        return m_devices;
    }

    // Automation (the input-hold edscript command): keys held down on top of the device snapshot,
    // so actions read them as pressed whether or not this input has focus (the raw IsKeyDown /
    // WasKeyPressed queries read SDL and don't see them).
    void SetSimulatedKey( KeyCode InKey, bool InDown );
    void ClearSimulatedKeys();

    void Update();
    void PostUpdate();

    // Fixed steps run zero or more times per frame. Between BeginFixedStep and EndFixedStep the
    // Was*Pressed / Was*Released queries (keys, mouse, gamepads and every player's actions) report
    // the edges since the previous step instead of this frame's, so a step sees each press and
    // release exactly once: edges from frames without a step carry over to the next one, and a
    // frame's later steps don't repeat them.
    void BeginFixedStep();
    void EndFixedStep();
    // Drops carried-over edges (frames that can't run a step, e.g. while paused).
    void DiscardFixedStepEdges();

    std::vector<KeyPressEvent> m_keyEventsThisFrame;
private:
    Vector2 MousePosition;
    Vector2 RelativeMousePosition;
    Vector2 Offset;

    bool WantsToCaptureMouse = false;
    bool CaptureInput = true;

    // Applies the cursor state (relative mode, confinement, visibility) this input asks for.
    void UpdateCursor();
    // The pointer is over the game: the editor Game View's image, or anywhere in a game window.
    bool IsPointerOnGame() const;
    // What this input has applied to SDL, so it only undoes its own changes.
    bool m_relativeMode = false;
    // Esc freed a locked cursor; cleared by a new lock request, Resume, or a click in the window.
    bool m_cursorFreed = false;
    bool m_cursorConfined = false;
    bool m_cursorHidden = false;
    SDL_Window* m_cursorWindow = nullptr;
    SDL_Rect m_cursorRect{ 0, 0, 0, 0 };

    Vector2 MouseScroll;
    Vector2 PreviousMouseScroll;

    const uint8_t* KeyboardState = nullptr;
    uint32_t MouseState = 0;
    const uint8_t* PreviousKeyboardState = nullptr;
    uint32_t PreviousMouseState = 0;
    KeyCode LastKeyPressed = (KeyCode)SDL_NUM_SCANCODES;
    IWindow* GameWindow = nullptr;

    InputDeviceState m_devices;
    InputDeviceState m_previousDevices;
    std::array<uint8_t, kKeyCount> m_simulatedKeys{};
    uint32_t m_simulatedMouseButtons = 0;
    GameViewMapping m_gameViewMapping;

    struct Edges
    {
        std::bitset<kKeyCount> KeysPressed;
        std::bitset<kKeyCount> KeysReleased;
        uint32_t MousePressed = 0;
        std::array<uint32_t, kMaxGamepads> PadsPressed{};
        std::array<uint32_t, kMaxGamepads> PadsReleased{};
    };
    Edges m_pendingEdges;   // since the last fixed step
    Edges m_stepEdges;      // what the running fixed step sees
    bool m_inFixedStep = false;
    InputActionSystem m_actions;
    InputPlayers m_players{ m_actions };
    SharedPtr<InputActionsResource> m_actionAsset;
    uint32_t m_actionVersion = 0;
    std::chrono::steady_clock::time_point m_lastUpdate;
    bool m_hasUpdated = false;

};
