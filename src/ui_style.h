// Shared look for every Mystic panel: soft shadow, double frame with corner studs, a round icon badge.
// Included INSIDE each mod's anonymous namespace after Rect/dRect/dCircle/dText exist.
#pragma once

inline uint32_t uiMul(uint32_t c, float k) {
  auto ch = [&](int sh) { return static_cast<uint32_t>(std::clamp(static_cast<float>((c >> sh) & 255) * k, 0.0f, 255.0f)); };
  return (c & 0xFF000000u) | (ch(16) << 16) | (ch(8) << 8) | ch(0);
}
inline uint32_t uiAlpha(uint32_t c, uint32_t a) { return (c & 0x00FFFFFFu) | (a << 24); }

// Frame around a panel `p` (body is drawn too). accent = frame colour.
inline void uiFrame(CmdList &v, const Rect &p, uint32_t accent, uint32_t body, float rad = 20.0f) {
  for (int i = 5; i >= 1; --i)
    dRect(v, p.x - static_cast<float>(i) * 3.0f, p.y - static_cast<float>(i) * 3.0f + 8.0f, p.w + static_cast<float>(i) * 6.0f,
          p.h + static_cast<float>(i) * 6.0f, rad + static_cast<float>(i) * 3.0f, 0x10000000u);
  dRect(v, p.x - 6, p.y - 6, p.w + 12, p.h + 12, rad + 6, uiMul(accent, 0.55f));    // dark outer ring
  dRect(v, p.x - 4, p.y - 4, p.w + 8, p.h + 8, rad + 4, accent);                    // bright frame
  dRect(v, p.x - 4, p.y - 4, p.w + 8, (p.h + 8) * 0.5f, rad + 4, 0x22FFFFFFu);      // frame shine
  dRect(v, p.x - 1.5f, p.y - 1.5f, p.w + 3, p.h + 3, rad + 1.5f, uiMul(accent, 0.6f)); // inner line
  dRect(v, p.x, p.y, p.w, p.h, rad, body);
  const float s[4][2] = {{p.x - 3, p.y - 3}, {p.x + p.w + 3, p.y - 3}, {p.x - 3, p.y + p.h + 3}, {p.x + p.w + 3, p.y + p.h + 3}};
  for (const auto &c : s) { dCircle(v, c[0], c[1], 7.5f, uiMul(accent, 0.45f)); dCircle(v, c[0], c[1], 5.5f, 0xFFFFE9A8u); dCircle(v, c[0] - 1.5f, c[1] - 1.5f, 2.2f, 0xFFFFFFFFu); }
}

// Round badge with a small picture. icon: 0 chat, 1 cat, 2 friends, 3 picture, 4 reply, 5 book
inline void uiBadge(CmdList &v, float cx, float cy, float r, uint32_t accent, int icon) {
  dCircle(v, cx, cy + 3, r + 3, 0x55000000u);
  dCircle(v, cx, cy, r + 3, uiMul(accent, 0.55f));
  dCircle(v, cx, cy, r, accent);
  dCircle(v, cx - r * 0.25f, cy - r * 0.35f, r * 0.62f, 0x26FFFFFFu);
  const float u = r / 20.0f;
  const uint32_t W = 0xFFFFFFFFu, D = uiMul(accent, 0.55f);
  auto R = [&](float x, float y, float w, float h, float rd, uint32_t c) { dRect(v, cx + x * u, cy + y * u, w * u, h * u, rd * u, c); };
  auto C = [&](float x, float y, float rr, uint32_t c) { dCircle(v, cx + x * u, cy + y * u, rr * u, c); };
  switch (icon) {
    case 0: R(-11, -9, 22, 15, 6, W); R(-6, 5, 6, 6, 1, W); C(-5, -2, 1.8f, D); C(0, -2, 1.8f, D); C(5, -2, 1.8f, D); break;
    case 1: R(-10, -13, 6, 9, 2, W); R(4, -13, 6, 9, 2, W); C(0, 0, 11, W); C(-4, -1, 1.8f, D); C(4, -1, 1.8f, D); R(-2, 3, 4, 2, 1, uiMul(accent, 0.8f)); break;
    case 2: R(-12, -10, 15, 10, 4, W); R(-3, -1, 15, 10, 4, 0xFFFFE9A8u); C(-8, -5, 1.4f, D); C(-4, -5, 1.4f, D); C(2, 4, 1.4f, D); C(6, 4, 1.4f, D); break;
    case 3: R(-11, -9, 22, 18, 3, W); C(5, -3, 3, 0xFFFFD84Au); R(-8, 1, 7, 6, 1, D); R(-2, -2, 7, 9, 1, uiMul(accent, 0.75f)); break;
    case 4: R(-12, -10, 17, 11, 4, W); R(-2, 1, 14, 10, 4, 0xFFFFE9A8u); R(3, 3, 3, 6, 1, D); R(7, 3, 3, 3, 1, D); break;
    default: R(-12, -9, 11, 17, 2, W); R(1, -9, 11, 17, 2, 0xFFFFE9A8u); R(-9, -4, 6, 2, 1, D); R(-9, 0, 6, 2, 1, D); R(4, -4, 6, 2, 1, D); R(4, 0, 6, 2, 1, D); break;
  }
}
