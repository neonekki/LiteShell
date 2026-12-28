// Animation: plays the motions of tokens.h on the compositor, so the UI thread draws nothing while something moves.
#include "ui.h"

template <class T>
static auto Frames() {
  if constexpr (std::is_same_v<T, float>) return g.comp.CreateScalarKeyFrameAnimation();
  else if constexpr (std::is_same_v<T, float2>) return g.comp.CreateVector2KeyFrameAnimation();
  else return g.comp.CreateVector3KeyFrameAnimation();
}

// Lands at once. An animation, because WinRT drops a property write that matches its own cache, which leaves a visual where a
// stopped animation had it.
template <class T>
static void Land(wuc::CompositionObject const& v, wchar_t const* prop, T to) {
  auto a = Frames<T>();
  a.InsertKeyFrame(0, to);
  a.InsertKeyFrame(1, to);
  a.Duration(ms(1));
  v.StartAnimation(prop, a);
}

// Displays with a dynamic refresh rate idle lower. Windows composes at their full rate from the first to the last frame of a motion.
static void Boost(bool on) {
  static const auto boost = reinterpret_cast<HRESULT(WINAPI*)(BOOL)>(
      GetProcAddress(LoadLibraryExW(L"dcomp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32), "DCompositionBoostCompositorClock"));
  static bool now = false;
  if (boost && std::exchange(now, on) != on) boost(on);
}

static ULONGLONG s_until = 0;  // tick count when the last motion ends

void EndBoost() {
  KillTimer(g.hwnd, kTimerBoost);
  s_until = 0;
  Boost(false);
}

template <class T>
static void Run(wuc::CompositionObject const& v, wchar_t const* prop, std::optional<T> from, T to, Motion const& m) {
  if (!look.animations) return Land(v, prop, to);
  auto a = Frames<T>();
  if (from) a.InsertKeyFrame(0, *from);
  a.InsertKeyFrame(1, to, g.comp.CreateCubicBezierEasingFunction({m.x1, m.y1}, {m.x2, m.y2}));
  a.Duration(ms(m.ms));
  v.StartAnimation(prop, a);
  const ULONGLONG now = GetTickCount64(), end = now + m.ms + 34;  // 2 frames at 60 Hz
  if (end <= s_until) return;
  s_until = end;
  Boost(true);
  SetTimer(g.hwnd, kTimerBoost, UINT(end - now), nullptr);
}

void Animate(wuc::CompositionObject const& v, wchar_t const* prop, std::optional<float> from, float to, Motion const& m) { Run(v, prop, from, to, m); }
void Animate(wuc::CompositionObject const& v, wchar_t const* prop, std::optional<float2> from, float2 to, Motion const& m) { Run(v, prop, from, to, m); }
void Animate(wuc::CompositionObject const& v, wchar_t const* prop, std::optional<float3> from, float3 to, Motion const& m) { Run(v, prop, from, to, m); }
void SetNow(wuc::CompositionObject const& v, wchar_t const* prop, float to) { Land(v, prop, to); }
void SetNow(wuc::CompositionObject const& v, wchar_t const* prop, float2 to) { Land(v, prop, to); }
void SetNow(wuc::CompositionObject const& v, wchar_t const* prop, float3 to) { Land(v, prop, to); }

void Play(std::function<void()> const& motions, std::function<void()> done) {
  if (!look.animations) return motions(), done();
  auto batch = g.comp.CreateScopedBatch(wuc::CompositionBatchTypes::Animation);
  motions();
  batch.End();
  batch.Completed([done = std::move(done)](auto&&, auto&&) {
    try {
      done();
    } catch (...) {
      LogError(L"after a motion");
    }
  });
}
