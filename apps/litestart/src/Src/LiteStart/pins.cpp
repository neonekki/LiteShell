// Pinned apps and folders: what can be done to the list of pins, saving it, and renaming a folder in the search box. No drawing.
#include "ui.h"

// shortcut: first-run pins matched by English display name; other languages start with fewer pins until the user pins.
constexpr wchar_t const* kDefaultPins[] = {L"File Explorer", L"Microsoft Edge", L"Settings",        L"Terminal",
                                           L"Notepad",       L"Calculator",     L"Photos",          L"Microsoft Store",
                                           L"Paint",         L"Snipping Tool",  L"Task Manager",    L"Control Panel"};

bool Pinned(std::wstring const& target) {
  return std::ranges::any_of(g.set.pins, [&](Pin const& p) { return std::ranges::find(p.apps, target) != p.apps.end(); });
}

void Unpin(std::vector<Pin>& pins, std::wstring const& target) {
  for (auto& p : pins) std::erase(p.apps, target);
  std::erase_if(pins, [](Pin const& p) { return p.apps.empty(); });
  for (auto& p : pins)
    if (p.apps.size() == 1) p.folder.clear();
}

void MovePin(std::vector<Pin>& pins, size_t from, size_t to) {
  if (from >= pins.size()) return;
  to = std::min(to, pins.size());
  if (to > from) std::rotate(pins.begin() + from, pins.begin() + from + 1, pins.begin() + to);
  else std::rotate(pins.begin() + to, pins.begin() + from, pins.begin() + from + 1);
}

void JoinPins(std::vector<Pin>& pins, size_t from, size_t into) {
  if (from == into || from >= pins.size() || into >= pins.size()) return;
  Pin moved = std::move(pins[from]);
  Pin& to = pins[into];
  to.apps.insert(to.apps.end(), moved.apps.begin(), moved.apps.end());
  if (to.folder.empty()) to.folder = L"Folder";
  pins.erase(pins.begin() + from);
}

void Ungroup(std::vector<Pin>& pins, size_t at) {
  if (at >= pins.size()) return;
  Pin folder = std::move(pins[at]);
  pins.erase(pins.begin() + at);
  for (size_t i = 0; i < folder.apps.size(); ++i) pins.insert(pins.begin() + at + i, {L"", {folder.apps[i]}});
}

void PinsChanged() {
  g.set.hasPins = true;
  SaveState(g.set);
  Refresh(true);
}

void FirstRunPins() {  // the default pins, once the app list is known
  for (auto name : kDefaultPins)
    for (auto& e : g.apps)
      if (e.name == name) {
        g.set.pins.push_back({L"", {e.target}});
        break;
      }
  g.set.hasPins = true;
  SaveState(g.set);
}

void StartRename(size_t pin) {
  if (pin >= g.set.pins.size()) return;
  SetWindowTextW(g.edit, L"");
  g.renaming = int(pin);
  g.rename = g.set.pins[pin].folder;
  SetWindowTextW(g.edit, g.rename.c_str());
  SendMessageW(g.edit, EM_SETSEL, 0, -1);
  SetFocus(g.edit);
  SetOver({});
  UpdateField();
}

void EndRename(bool keep) {
  if (g.renaming < 0) return;
  const size_t pin = size_t(std::exchange(g.renaming, -1));
  SetWindowTextW(g.edit, L"");
  const size_t a = g.rename.find_first_not_of(L' '), b = g.rename.find_last_not_of(L' ');
  if (keep && a != g.rename.npos && pin < g.set.pins.size()) {
    g.set.pins[pin].folder = g.rename.substr(a, b - a + 1);
    PinsChanged();
  }
  UpdateField();
}

int PinsSelfCheck() {
  int failed = 0;
  auto check = [&](std::vector<Pin> const& pins, std::wstring_view want) {
    std::wstring got;
    for (auto& p : pins) {
      if (!p.folder.empty()) got += L'(';
      for (auto& a : p.apps) got += a;
      if (!p.folder.empty()) got += L')';
    }
    if (got != want) ++failed, LOG(L"selftest: pins are %s, not %s", got.c_str(), std::wstring(want).c_str());
  };
  std::vector<Pin> pins{{L"", {L"a"}}, {L"", {L"b"}}, {L"", {L"c"}}, {L"", {L"d"}}};
  MovePin(pins, 0, 2), check(pins, L"bacd");
  MovePin(pins, 3, 0), check(pins, L"dbac");
  MovePin(pins, 1, 4), check(pins, L"dacb");
  MovePin(pins, 1, 1), check(pins, L"dacb");
  JoinPins(pins, 0, 2), check(pins, L"a(cd)b");
  JoinPins(pins, 2, 1), check(pins, L"a(cdb)");
  Ungroup(pins, 1), check(pins, L"acdb");
  JoinPins(pins, 1, 0), Unpin(pins, L"a"), check(pins, L"cdb");
  Unpin(pins, L"d"), check(pins, L"cb");
  return failed;
}
