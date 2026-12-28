// tokens.h: every color, text style, distance, corner and duration of the menu. The colors come from appearance.h, the rest from
// docs/PLAN.md. Nothing else in the menu names a number for these.
#pragma once
#include "litestart.h"
#include "appearance.h"

// ---- colors, 0xAARRGGBB in look.c
extern LiteLook look;
extern float textScale;  // Windows' text size setting, 1 to 2.25
bool LoadLook();         // reads both again; true when something changed

inline unsigned Accent() { return 0xFF000000 | look.accent; }          // fills and the selection bar
inline unsigned AccentText() { return 0xFF000000 | look.accentText; }  // links and colored text
inline unsigned OnAccent() { return 0xFF000000 | look.onAccent; }      // text on an accent fill

// ---- type: Segoe UI Variable, times textScale
enum class Type { Caption, Body, Strong, Subtitle, Title, Mono };  // 12/16, 14/20, 14/20 semibold, 20/28 semibold, 28/36 semibold

// ---- distances in DIPs
namespace gap {
constexpr float xs = 4, s = 8, m = 12, l = 16, xl = 24, xxl = 32;
}
constexpr float kRadius = 4, kPanelRadius = 8;  // rows and controls; the panel and menus

// ---- motion
struct Motion {
  int ms;
  float x1, y1, x2, y2;  // the easing curve
};
constexpr Motion kFade{83, 0, 0, 1, 1};            // hover, press and everything that only fades
constexpr Motion kEnter{167, 0, 0, 0, 1};          // Bar and menus open, a folder opens, a page changes, a list scrolls
constexpr Motion kOpen{250, 0, 0, 0, 1};           // Classic opens
constexpr Motion kMove{167, .55f, .55f, 0, 1};     // the selection moves, the panel grows
constexpr Motion kLeave{167, 1, 0, 1, 1};          // the menu closes
