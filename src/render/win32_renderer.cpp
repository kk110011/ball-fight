#include "render/renderer.h"

// Windows 头文件的固定前置（见 docs/HANDOFF.md 复现注意）
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <memory>
#include <numbers>
#include <string>

#include "core/config.h"
#include "core/world.h"

namespace ball_fight {
namespace {

constexpr wchar_t kClassName[] = L"BallFightWindow";
constexpr wchar_t kWindowTitle[] = L"Ball Fight · 电子斗蛐蛐";

// —— 布局（像素）：客户区固定大小，场地等比映射（见 DESIGN §2.1）——
constexpr int kClientWidth = 820;
constexpr int kClientHeight = 890;
constexpr int kArenaLeft = 10;
constexpr int kArenaTop = 80;
constexpr int kArenaPixel = 800;
constexpr double kScale = static_cast<double>(kArenaPixel) / kArenaSize;

// —— HUD 布局 ——
constexpr int kHudMargin = 14;
constexpr int kHpBarWidth = 300;
constexpr int kHpBarHeight = 16;
constexpr int kHpBarTop = 38;

// —— 配色 ——
constexpr COLORREF kColorBackground = RGB(20, 20, 26);
constexpr COLORREF kColorArena = RGB(30, 30, 40);
constexpr COLORREF kColorArenaBorder = RGB(130, 130, 150);
constexpr COLORREF kColorOverlay = RGB(14, 14, 18);
constexpr COLORREF kColorHpBack = RGB(55, 55, 65);
constexpr COLORREF kColorText = RGB(230, 230, 235);
constexpr COLORREF kColorHpText = RGB(255, 255, 255);  // 球内血量数字
constexpr COLORREF kColorRed = RGB(235, 70, 70);
constexpr COLORREF kColorBlue = RGB(70, 130, 240);
constexpr COLORREF kColorRedBullet = RGB(255, 170, 60);
constexpr COLORREF kColorBlueBullet = RGB(120, 210, 255);
constexpr COLORREF kColorGasRed = RGB(140, 210, 70);   // 红方毒气（黄绿）
constexpr COLORREF kColorGasBlue = RGB(60, 200, 150);  // 蓝方毒气（青绿）
constexpr COLORREF kColorMineBody = RGB(68, 63, 54);     // 地雷雷体（暗色金属）
constexpr COLORREF kColorMinePit = RGB(16, 16, 22);      // 地雷坑底（比场地更暗）
constexpr COLORREF kColorMineRim = RGB(66, 62, 56);      // 坑沿土色
constexpr COLORREF kColorMineHorn = RGB(58, 54, 46);     // 触角
constexpr COLORREF kColorMineEdge = RGB(116, 108, 94);   // 雷体描边
constexpr COLORREF kColorMineHi = RGB(84, 78, 67);       // 雷体受光面（只比雷体略亮）
constexpr int kMineGlowSize = 64;  // 地雷指示灯柔光贴图边长

// 颜色线性混合：t=0 → a，t=1 → b。
COLORREF MixColor(COLORREF a, COLORREF b, double t) {
  t = std::clamp(t, 0.0, 1.0);
  const auto mix = [t](int ca, int cb) {
    return static_cast<int>(std::lround(ca + (cb - ca) * t));
  };
  return RGB(mix(GetRValue(a), GetRValue(b)),
             mix(GetGValue(a), GetGValue(b)),
             mix(GetBValue(a), GetBValue(b)));
}

int ToScreenX(double arena_x) {
  return kArenaLeft + static_cast<int>(std::lround(arena_x * kScale));
}

int ToScreenY(double arena_y) {
  return kArenaTop + static_cast<int>(std::lround(arena_y * kScale));
}

int ScaleLength(double length) {
  return static_cast<int>(std::lround(length * kScale));
}

// —— 毒气贴图（程序化生成，预乘 alpha 的 32bpp DIB）——
// 径向柔边 × 2 层 value noise 做出烟团的块状起伏，交给 AlphaBlend 半透明叠加，
// 比实心圆自然得多；每种颜色生成几张不同纹理，按位置固定挑一张，轨迹不死板。
constexpr int kGasSpriteSize = 256;   // 贴图边长（像素）
constexpr int kGasVariantCount = 3;   // 每种颜色几张不同纹理

std::uint32_t Hash2D(int x, int y, std::uint32_t seed) {
  std::uint32_t h = static_cast<std::uint32_t>(x) * 374761393u +
                    static_cast<std::uint32_t>(y) * 668265263u +
                    seed * 2246822519u;
  h ^= h >> 13;
  h *= 1274126177u;
  h ^= h >> 16;
  return h;
}

// 平滑 value noise：格点随机值 + smoothstep 双线性插值，返回 [0, 1]
double ValueNoise(double x, double y, std::uint32_t seed) {
  const int x0 = static_cast<int>(std::floor(x));
  const int y0 = static_cast<int>(std::floor(y));
  const double fx = x - x0;
  const double fy = y - y0;
  const double sx = fx * fx * (3.0 - 2.0 * fx);
  const double sy = fy * fy * (3.0 - 2.0 * fy);
  const auto at = [seed](int gx, int gy) {
    return static_cast<double>(Hash2D(gx, gy, seed) & 0xFFFFFFu) /
           16777215.0;
  };
  const double top = at(x0, y0) * (1.0 - sx) + at(x0 + 1, y0) * sx;
  const double bottom =
      at(x0, y0 + 1) * (1.0 - sx) + at(x0 + 1, y0 + 1) * sx;
  return top * (1.0 - sy) + bottom * sy;
}

// 生成一张毒气团贴图：径向柔边 × 噪声起伏，颜色预乘 alpha
HBITMAP CreateGasSprite(COLORREF color, std::uint32_t seed) {
  BITMAPINFO bmi{};
  bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bmi.bmiHeader.biWidth = kGasSpriteSize;
  bmi.bmiHeader.biHeight = -kGasSpriteSize;  // 负值 = top-down
  bmi.bmiHeader.biPlanes = 1;
  bmi.bmiHeader.biBitCount = 32;
  bmi.bmiHeader.biCompression = BI_RGB;
  void* bits = nullptr;
  HBITMAP bitmap =
      CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (!bitmap || !bits) return nullptr;

  const int cb = GetBValue(color);
  const int cg = GetGValue(color);
  const int cr = GetRValue(color);
  auto* pixels = static_cast<std::uint8_t*>(bits);
  for (int y = 0; y < kGasSpriteSize; ++y) {
    for (int x = 0; x < kGasSpriteSize; ++x) {
      const double nx = (x + 0.5) / kGasSpriteSize * 2.0 - 1.0;
      const double ny = (y + 0.5) / kGasSpriteSize * 2.0 - 1.0;
      const double r = std::sqrt(nx * nx + ny * ny);
      const double edge = std::clamp(1.0 - r, 0.0, 1.0);
      const double falloff = edge * edge * (3.0 - 2.0 * edge);  // smoothstep
      const double puff = 0.55 * ValueNoise(x / 44.0, y / 44.0, seed) +
                          0.45 * ValueNoise(x / 19.0, y / 19.0, seed + 977u);
      const double alpha =
          std::clamp(falloff * (0.30 + 0.70 * puff), 0.0, 1.0);
      std::uint8_t* p =
          pixels + (static_cast<std::size_t>(y) * kGasSpriteSize + x) * 4;
      p[0] = static_cast<std::uint8_t>(cb * alpha);
      p[1] = static_cast<std::uint8_t>(cg * alpha);
      p[2] = static_cast<std::uint8_t>(cr * alpha);
      p[3] = static_cast<std::uint8_t>(alpha * 255.0 + 0.5);
    }
  }
  return bitmap;
}

// 生成一张柔和的圆形光晕贴图（预乘 alpha）：中心实、边缘平滑衰减到 0。
// 给地雷指示灯当「灯泡光晕」用；纯色不掺白，不会发白。
HBITMAP CreateMineGlowSprite(COLORREF color) {
  BITMAPINFO bmi{};
  bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bmi.bmiHeader.biWidth = kMineGlowSize;
  bmi.bmiHeader.biHeight = -kMineGlowSize;  // 负值 = top-down
  bmi.bmiHeader.biPlanes = 1;
  bmi.bmiHeader.biBitCount = 32;
  bmi.bmiHeader.biCompression = BI_RGB;
  void* bits = nullptr;
  HBITMAP bitmap =
      CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (!bitmap || !bits) return nullptr;

  const int cb = GetBValue(color);
  const int cg = GetGValue(color);
  const int cr = GetRValue(color);
  auto* pixels = static_cast<std::uint8_t*>(bits);
  for (int y = 0; y < kMineGlowSize; ++y) {
    for (int x = 0; x < kMineGlowSize; ++x) {
      const double nx = (x + 0.5) / kMineGlowSize * 2.0 - 1.0;
      const double ny = (y + 0.5) / kMineGlowSize * 2.0 - 1.0;
      const double r = std::sqrt(nx * nx + ny * ny);
      const double edge = std::clamp(1.0 - r, 0.0, 1.0);
      const double alpha = edge * edge;  // 中心最亮、向外二次衰减
      std::uint8_t* p =
          pixels + (static_cast<std::size_t>(y) * kMineGlowSize + x) * 4;
      p[0] = static_cast<std::uint8_t>(cb * alpha);
      p[1] = static_cast<std::uint8_t>(cg * alpha);
      p[2] = static_cast<std::uint8_t>(cr * alpha);
      p[3] = static_cast<std::uint8_t>(alpha * 255.0 + 0.5);
    }
  }
  return bitmap;
}

// Win32 GDI 双缓冲渲染器：所有绘制先进内存位图，再一次性 BitBlt 到窗口。
class Win32Renderer final : public Renderer {
 public:
  Win32Renderer() = default;
  ~Win32Renderer() override;

  bool Init();

  // Renderer
  bool PumpMessages() override;
  bool TakeRestartRequest() override;
  bool TakeMuteToggle() override;
  void Draw(const World& world) override;
  const void* FrameBits(int* width, int* height, int* stride) override;

 private:
  static LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wparam,
                                  LPARAM lparam);

  void OnKeyDown(WPARAM key);
  void DrawBall(const Ball& ball, HBRUSH base_brush, COLORREF base_color,
                double time);
  void DrawMines(const World& world);
  void DrawPoisonClouds(const World& world);
  void DrawEffects(const World& world);
  void DrawHpBar(int x, int y, int width, int height, double ratio,
                 HBRUSH fill_brush);
  void DrawHud(const World& world);
  void DrawEndOverlay(const World& world);
  void DrawTextLine(int x, int y, COLORREF color, const wchar_t* text);
  int TextWidth(const wchar_t* text) const;
  void DrawCenteredText(int y, COLORREF color, const wchar_t* text);
  void Present();

  HWND hwnd_ = nullptr;
  HDC mem_dc_ = nullptr;
  HBITMAP back_bmp_ = nullptr;
  HBITMAP old_bmp_ = nullptr;
  void* dib_bits_ = nullptr;  // DIB 后台缓冲像素（录像用）
  bool running_ = true;
  bool restart_requested_ = false;
  bool mute_toggle_requested_ = false;

  HFONT font_small_ = nullptr;
  HFONT font_ball_ = nullptr;    // 球内血量数字
  HFONT font_damage_ = nullptr;  // 上浮伤害数字
  HFONT font_big_ = nullptr;
  HBRUSH brush_background_ = nullptr;
  HBRUSH brush_arena_ = nullptr;
  HBRUSH brush_overlay_ = nullptr;
  HBRUSH brush_hp_back_ = nullptr;
  HBRUSH brush_red_ = nullptr;
  HBRUSH brush_blue_ = nullptr;
  HBRUSH brush_red_bullet_ = nullptr;
  HBRUSH brush_blue_bullet_ = nullptr;
  HPEN pen_border_ = nullptr;
  // 地雷的静态外观资源（颜色和形状固定，Init 创建一次）
  HBRUSH brush_mine_pit_ = nullptr;
  HPEN pen_mine_rim_ = nullptr;
  HBRUSH brush_mine_horn_ = nullptr;
  HBRUSH brush_mine_body_ = nullptr;
  HPEN pen_mine_edge_ = nullptr;
  HBRUSH brush_mine_hi_ = nullptr;
  // 地雷贴图：[0]=红方光晕（橙） [1]=蓝方光晕（青）
  HDC gas_dc_ = nullptr;
  HBITMAP gas_sprites_[2][kGasVariantCount] = {};
  HBITMAP mine_glow_sprites_[2] = {};
};

Win32Renderer::~Win32Renderer() {
  // 先销毁窗口（可能触发 WM_PAINT 访问 mem_dc_），再释放 GDI 资源
  if (hwnd_) DestroyWindow(hwnd_);

  if (mem_dc_ && old_bmp_) SelectObject(mem_dc_, old_bmp_);
  if (back_bmp_) DeleteObject(back_bmp_);
  if (mem_dc_) DeleteDC(mem_dc_);

  if (gas_dc_) DeleteDC(gas_dc_);
  for (int owner = 0; owner < 2; ++owner) {
    for (int v = 0; v < kGasVariantCount; ++v) {
      if (gas_sprites_[owner][v]) DeleteObject(gas_sprites_[owner][v]);
    }
    if (mine_glow_sprites_[owner]) DeleteObject(mine_glow_sprites_[owner]);
  }

  for (HGDIOBJ obj : {static_cast<HGDIOBJ>(font_small_),
                      static_cast<HGDIOBJ>(font_ball_),
                      static_cast<HGDIOBJ>(font_damage_),
                      static_cast<HGDIOBJ>(font_big_),
                      static_cast<HGDIOBJ>(brush_background_),
                      static_cast<HGDIOBJ>(brush_arena_),
                      static_cast<HGDIOBJ>(brush_overlay_),
                      static_cast<HGDIOBJ>(brush_hp_back_),
                      static_cast<HGDIOBJ>(brush_red_),
                      static_cast<HGDIOBJ>(brush_blue_),
                      static_cast<HGDIOBJ>(brush_red_bullet_),
                      static_cast<HGDIOBJ>(brush_blue_bullet_),
                      static_cast<HGDIOBJ>(pen_border_),
                      static_cast<HGDIOBJ>(brush_mine_pit_),
                      static_cast<HGDIOBJ>(pen_mine_rim_),
                      static_cast<HGDIOBJ>(brush_mine_horn_),
                      static_cast<HGDIOBJ>(brush_mine_body_),
                      static_cast<HGDIOBJ>(pen_mine_edge_),
                      static_cast<HGDIOBJ>(brush_mine_hi_)}) {
    if (obj) DeleteObject(obj);
  }
}

bool Win32Renderer::Init() {
  HINSTANCE instance = GetModuleHandleW(nullptr);

  WNDCLASSW wc{};
  wc.style = CS_HREDRAW | CS_VREDRAW;
  wc.lpfnWndProc = &Win32Renderer::WndProc;
  wc.hInstance = instance;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.lpszClassName = kClassName;
  RegisterClassW(&wc);  // 重复注册会失败，忽略即可

  const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
  RECT rc{0, 0, kClientWidth, kClientHeight};
  AdjustWindowRect(&rc, style, FALSE);
  hwnd_ = CreateWindowExW(0, kClassName, kWindowTitle, style, CW_USEDEFAULT,
                          CW_USEDEFAULT, rc.right - rc.left,
                          rc.bottom - rc.top, nullptr, nullptr, instance, this);
  if (!hwnd_) return false;

  ShowWindow(hwnd_, SW_SHOW);
  UpdateWindow(hwnd_);

  // 后台缓冲：内存 DC + 32bpp DIB（top-down），方便直接读像素（录像用）
  HDC screen_dc = GetDC(hwnd_);
  mem_dc_ = CreateCompatibleDC(screen_dc);
  BITMAPINFO bmi{};
  bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bmi.bmiHeader.biWidth = kClientWidth;
  bmi.bmiHeader.biHeight = -kClientHeight;  // 负值 = top-down
  bmi.bmiHeader.biPlanes = 1;
  bmi.bmiHeader.biBitCount = 32;
  bmi.bmiHeader.biCompression = BI_RGB;
  back_bmp_ = CreateDIBSection(screen_dc, &bmi, DIB_RGB_COLORS, &dib_bits_,
                               nullptr, 0);
  ReleaseDC(hwnd_, screen_dc);
  if (!mem_dc_ || !back_bmp_) return false;
  old_bmp_ = static_cast<HBITMAP>(SelectObject(mem_dc_, back_bmp_));

  brush_background_ = CreateSolidBrush(kColorBackground);
  brush_arena_ = CreateSolidBrush(kColorArena);
  brush_overlay_ = CreateSolidBrush(kColorOverlay);
  brush_hp_back_ = CreateSolidBrush(kColorHpBack);
  brush_red_ = CreateSolidBrush(kColorRed);
  brush_blue_ = CreateSolidBrush(kColorBlue);
  brush_red_bullet_ = CreateSolidBrush(kColorRedBullet);
  brush_blue_bullet_ = CreateSolidBrush(kColorBlueBullet);
  pen_border_ = CreatePen(PS_SOLID, 3, kColorArenaBorder);
  brush_mine_pit_ = CreateSolidBrush(kColorMinePit);
  pen_mine_rim_ = CreatePen(PS_SOLID, 2, kColorMineRim);
  brush_mine_horn_ = CreateSolidBrush(kColorMineHorn);
  brush_mine_body_ = CreateSolidBrush(kColorMineBody);
  pen_mine_edge_ = CreatePen(PS_SOLID, 2, kColorMineEdge);
  brush_mine_hi_ = CreateSolidBrush(kColorMineHi);

  font_small_ = CreateFontW(-15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                            CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                            DEFAULT_PITCH | FF_DONTCARE,
                            L"Microsoft YaHei UI");
  font_ball_ = CreateFontW(-18, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
  font_damage_ = CreateFontW(-24, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH | FF_DONTCARE,
                             L"Microsoft YaHei UI");
  font_big_ = CreateFontW(-56, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                          CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                          DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");

  // 毒气贴图（红方黄绿 / 蓝方青绿，各 3 种噪声纹理变体）
  gas_dc_ = CreateCompatibleDC(nullptr);
  if (!gas_dc_) return false;
  const COLORREF gas_colors[2] = {kColorGasRed, kColorGasBlue};
  for (int owner = 0; owner < 2; ++owner) {
    for (int v = 0; v < kGasVariantCount; ++v) {
      gas_sprites_[owner][v] = CreateGasSprite(
          gas_colors[owner],
          7919u * static_cast<std::uint32_t>(v + 1) +
              131u * static_cast<std::uint32_t>(owner + 1));
      if (!gas_sprites_[owner][v]) return false;
    }
  }
  // 地雷指示灯柔光贴图（红方橙 / 蓝方青，纯色不掺白）
  mine_glow_sprites_[0] = CreateMineGlowSprite(kColorRedBullet);
  mine_glow_sprites_[1] = CreateMineGlowSprite(kColorBlueBullet);
  if (!mine_glow_sprites_[0] || !mine_glow_sprites_[1]) return false;
  return true;
}

LRESULT CALLBACK Win32Renderer::WndProc(HWND hwnd, UINT message,
                                        WPARAM wparam, LPARAM lparam) {
  if (message == WM_NCCREATE) {
    // CreateWindowExW 期间就带上 this 指针，后续消息才能找到实例
    const auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                      reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    return TRUE;
  }

  auto* self = reinterpret_cast<Win32Renderer*>(
      GetWindowLongPtrW(hwnd, GWLP_USERDATA));

  switch (message) {
    case WM_PAINT: {
      PAINTSTRUCT paint;
      HDC dc = BeginPaint(hwnd, &paint);
      if (self && self->mem_dc_) {
        BitBlt(dc, 0, 0, kClientWidth, kClientHeight, self->mem_dc_, 0, 0,
               SRCCOPY);
      }
      EndPaint(hwnd, &paint);
      return 0;
    }
    case WM_KEYDOWN:
      if (self) self->OnKeyDown(wparam);
      return 0;
    case WM_CLOSE:
      DestroyWindow(hwnd);
      return 0;
    case WM_DESTROY:
      if (self) self->running_ = false;
      PostQuitMessage(0);
      return 0;
    default:
      return DefWindowProcW(hwnd, message, wparam, lparam);
  }
}

void Win32Renderer::OnKeyDown(WPARAM key) {
  if (key == 'R') restart_requested_ = true;
  if (key == 'M') mute_toggle_requested_ = true;
  if (key == VK_ESCAPE) running_ = false;
}

bool Win32Renderer::PumpMessages() {
  MSG msg;
  while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
    if (msg.message == WM_QUIT) running_ = false;
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  return running_;
}

bool Win32Renderer::TakeRestartRequest() {
  const bool requested = restart_requested_;
  restart_requested_ = false;
  return requested;
}

bool Win32Renderer::TakeMuteToggle() {
  const bool requested = mute_toggle_requested_;
  mute_toggle_requested_ = false;
  return requested;
}

const void* Win32Renderer::FrameBits(int* width, int* height, int* stride) {
  if (!dib_bits_) return nullptr;
  *width = kClientWidth;
  *height = kClientHeight;
  *stride = kClientWidth * 4;
  return dib_bits_;
}

void Win32Renderer::Draw(const World& world) {
  const RECT client{0, 0, kClientWidth, kClientHeight};
  FillRect(mem_dc_, &client, brush_background_);

  const RECT arena{kArenaLeft, kArenaTop, kArenaLeft + kArenaPixel,
                   kArenaTop + kArenaPixel};
  FillRect(mem_dc_, &arena, brush_arena_);

  // 场地边框
  const HGDIOBJ old_pen = SelectObject(mem_dc_, pen_border_);
  const HGDIOBJ old_brush = SelectObject(mem_dc_, GetStockObject(NULL_BRUSH));
  Rectangle(mem_dc_, arena.left, arena.top, arena.right, arena.bottom);
  SelectObject(mem_dc_, old_pen);
  SelectObject(mem_dc_, old_brush);

  // 地雷埋在地下：最底层；毒气云画在地面层（子弹、球之下）
  DrawMines(world);
  DrawPoisonClouds(world);

  // 子弹（画在球的下层）
  const HGDIOBJ old_pen2 = SelectObject(mem_dc_, GetStockObject(NULL_PEN));
  for (const Projectile& p : world.projectiles()) {
    const int r = std::max(2, ScaleLength(p.radius));
    const int cx = ToScreenX(p.pos.x);
    const int cy = ToScreenY(p.pos.y);
    const HGDIOBJ old = SelectObject(
        mem_dc_,
        p.owner == Team::kRed ? brush_red_bullet_ : brush_blue_bullet_);
    Ellipse(mem_dc_, cx - r, cy - r, cx + r, cy + r);
    SelectObject(mem_dc_, old);
  }
  SelectObject(mem_dc_, old_pen2);

  DrawBall(world.red(), brush_red_, kColorRed, world.elapsed_time());
  DrawBall(world.blue(), brush_blue_, kColorBlue, world.elapsed_time());

  DrawEffects(world);  // 特效画在球之上，保证可见

  DrawHud(world);
  if (world.state() != MatchState::kOngoing) {
    DrawEndOverlay(world);
  }

  Present();
}

void Win32Renderer::DrawBall(const Ball& ball, HBRUSH base_brush,
                             COLORREF base_color, double time) {
  // 受击闪白：用 hit_flash 把球色向白色混合
  HBRUSH brush = base_brush;
  bool temporary = false;
  if (ball.hit_flash > 0.0) {
    brush = CreateSolidBrush(MixColor(base_color, RGB(255, 255, 255),
                                      ball.hit_flash * 0.85));
    temporary = true;
  }

  const int cx = ToScreenX(ball.pos.x);
  const int cy = ToScreenY(ball.pos.y);
  const int r = ScaleLength(ball.radius);

  // 地刺球：12 根随对局时间旋转的尖刺（纯视觉，不参与碰撞判定）
  if (ball.attack == AttackKind::kSpike) {
    constexpr int kSpikeCount = 12;
    constexpr double kTwoPi = 2.0 * std::numbers::pi;
    const int inner = r - 2;
    const int outer = r + ScaleLength(12.0);
    const HPEN spike_pen =
        CreatePen(PS_SOLID, 5, MixColor(base_color, RGB(255, 255, 255), 0.2));
    const HGDIOBJ old_spike_pen = SelectObject(mem_dc_, spike_pen);
    for (int i = 0; i < kSpikeCount; ++i) {
      const double angle = time * 1.2 + kTwoPi * i / kSpikeCount;
      const double dx = std::cos(angle);
      const double dy = std::sin(angle);
      MoveToEx(mem_dc_, cx + static_cast<int>(std::lround(dx * inner)),
               cy + static_cast<int>(std::lround(dy * inner)), nullptr);
      LineTo(mem_dc_, cx + static_cast<int>(std::lround(dx * outer)),
             cy + static_cast<int>(std::lround(dy * outer)));
    }
    SelectObject(mem_dc_, old_spike_pen);
    DeleteObject(spike_pen);
  }

  // 受击时再加一圈亮白描边，命中反馈更明显
  HPEN flash_pen = nullptr;
  HGDIOBJ old_pen = nullptr;
  if (ball.hit_flash > 0.0) {
    flash_pen = CreatePen(PS_SOLID, 4,
                          MixColor(RGB(255, 255, 255), base_color,
                                   1.0 - ball.hit_flash));
    old_pen = SelectObject(mem_dc_, flash_pen);
  } else {
    old_pen = SelectObject(mem_dc_, GetStockObject(NULL_PEN));
  }
  const HGDIOBJ old_brush = SelectObject(mem_dc_, brush);
  Ellipse(mem_dc_, cx - r, cy - r, cx + r, cy + r);
  SelectObject(mem_dc_, old_brush);
  SelectObject(mem_dc_, old_pen);
  if (flash_pen) DeleteObject(flash_pen);

  if (temporary) DeleteObject(brush);

  // 球内居中显示当前血量，观战更直观
  wchar_t text[16];
  std::swprintf(text, 16, L"%.0f", std::max(0.0, ball.hp));
  const int text_len = static_cast<int>(std::wcslen(text));
  const HGDIOBJ old_font = SelectObject(mem_dc_, font_ball_);
  SetBkMode(mem_dc_, TRANSPARENT);
  SetTextColor(mem_dc_, kColorHpText);
  SIZE text_size{};
  GetTextExtentPoint32W(mem_dc_, text, text_len, &text_size);
  TextOutW(mem_dc_, cx - text_size.cx / 2, cy - text_size.cy / 2, text,
           text_len);
  SelectObject(mem_dc_, old_font);
}

// 地雷外观（自下而上）：暗色土坑 + 浅色坑沿 → 8 根触角 → 金属雷体 + 高光
// → 埋雷方颜色的呼吸灯（光晕 + 亮芯）。视觉半径 = 判定半径 ×1.4，更醒目。
void Win32Renderer::DrawMines(const World& world) {
  if (world.mines().empty()) return;
  constexpr int kHornCount = 8;
  constexpr double kTwoPi = 2.0 * std::numbers::pi;
  // 呼吸灯全部地雷同步（用对局时间算），像引信一跳一跳
  const double pulse = 0.5 + 0.5 * std::sin(world.elapsed_time() * 5.0);
  const HGDIOBJ old_sprite = SelectObject(gas_dc_, mine_glow_sprites_[0]);

  for (const Mine& mine : world.mines()) {
    const int cx = ToScreenX(mine.pos.x);
    const int cy = ToScreenY(mine.pos.y);
    const int r = std::max(10, ScaleLength(mine.radius * 1.4));

    // 1) 地上的坑：暗色圆 + 浅色土沿
    const int pit_r = r + 4;
    HGDIOBJ old_brush = SelectObject(mem_dc_, brush_mine_pit_);
    HGDIOBJ old_pen = SelectObject(mem_dc_, pen_mine_rim_);
    Ellipse(mem_dc_, cx - pit_r, cy - pit_r, cx + pit_r, cy + pit_r);

    // 2) 触角：8 根小三角，绕雷体一圈（经典地雷造型）
    SelectObject(mem_dc_, brush_mine_horn_);
    SelectObject(mem_dc_, GetStockObject(NULL_PEN));
    const auto at = [&](double ang, double rad) {
      return POINT{
          static_cast<LONG>(cx + std::lround(std::cos(ang) * rad)),
          static_cast<LONG>(cy + std::lround(std::sin(ang) * rad))};
    };
    for (int i = 0; i < kHornCount; ++i) {
      const double a = kTwoPi * i / kHornCount + 0.4;
      const double r_in = r * 0.86;
      const double r_out = r * 1.34;
      POINT pts[3] = {at(a - 0.21, r_in), at(a + 0.21, r_in), at(a, r_out)};
      Polygon(mem_dc_, pts, 3);
    }

    // 3) 雷体：暗色金属圆 + 略亮的受光面（只比雷体亮一点，
    //    不能做成大块浅色圆，否则看起来像“小白圈”）
    SelectObject(mem_dc_, brush_mine_body_);
    SelectObject(mem_dc_, pen_mine_edge_);
    Ellipse(mem_dc_, cx - r, cy - r, cx + r, cy + r);
    const int hi_r = std::max(2, r * 3 / 5);
    const int hi_x = cx - r / 10;
    const int hi_y = cy - r / 10;
    SelectObject(mem_dc_, brush_mine_hi_);
    SelectObject(mem_dc_, GetStockObject(NULL_PEN));
    Ellipse(mem_dc_, hi_x - hi_r, hi_y - hi_r, hi_x + hi_r, hi_y + hi_r);

    // 4) 中央指示灯：埋雷方颜色，纯色柔光晕（AlphaBlend 贴图，不发白）
    //    + 纯色亮芯，随脉冲忽明忽暗
    const int owner = mine.owner == Team::kRed ? 0 : 1;
    const COLORREF base =
        mine.owner == Team::kRed ? kColorRedBullet : kColorBlueBullet;
    const int glow_r = std::max(6, r);  // 光晕直径 = 雷体直径（边缘淡出）
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.SourceConstantAlpha = static_cast<BYTE>(
        std::lround(255.0 * (0.35 + 0.65 * pulse) * 0.85));
    blend.AlphaFormat = AC_SRC_ALPHA;
    SelectObject(gas_dc_, mine_glow_sprites_[owner]);
    AlphaBlend(mem_dc_, cx - glow_r, cy - glow_r, glow_r * 2, glow_r * 2,
               gas_dc_, 0, 0, kMineGlowSize, kMineGlowSize, blend);

    const int core_r = std::max(2, r / 5);
    const HBRUSH core = CreateSolidBrush(
        MixColor(kColorMineBody, base, 0.65 + 0.35 * pulse));
    SelectObject(mem_dc_, core);
    Ellipse(mem_dc_, cx - core_r, cy - core_r, cx + core_r, cy + core_r);

    SelectObject(mem_dc_, old_brush);
    SelectObject(mem_dc_, old_pen);
    DeleteObject(core);
  }
  SelectObject(gas_dc_, old_sprite);
}

void Win32Renderer::DrawPoisonClouds(const World& world) {
  if (!gas_dc_) return;
  const HGDIOBJ old_bmp = SelectObject(gas_dc_, gas_sprites_[0][0]);
  for (const PoisonCloud& cloud : world.poison_clouds()) {
    // 前 0.25 s 淡入、最后 1.2 s 淡出；贴图自带噪声纹理，叠加出烟团感
    const double age = kPoison.cloud_lifetime - cloud.time_left;
    const double fade = std::clamp(age / 0.25, 0.0, 1.0) *
                        std::clamp(cloud.time_left / 1.2, 0.0, 1.0);
    const int alpha = static_cast<int>(std::lround(255.0 * 0.62 * fade));
    if (alpha <= 0) continue;

    // 按毒气云位置固定挑一张纹理变体（云不动，同一团不会闪变）
    const int variant = static_cast<int>(
        Hash2D(static_cast<int>(std::lround(cloud.pos.x * 0.37)),
               static_cast<int>(std::lround(cloud.pos.y * 0.53)), 5u) %
        kGasVariantCount);
    const int owner = cloud.owner == Team::kRed ? 0 : 1;
    SelectObject(gas_dc_, gas_sprites_[owner][variant]);

    const int cx = ToScreenX(cloud.pos.x);
    const int cy = ToScreenY(cloud.pos.y);
    const int r = ScaleLength(cloud.radius);
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.SourceConstantAlpha = static_cast<BYTE>(alpha);
    blend.AlphaFormat = AC_SRC_ALPHA;
    AlphaBlend(mem_dc_, cx - r, cy - r, r * 2, r * 2, gas_dc_, 0, 0,
               kGasSpriteSize, kGasSpriteSize, blend);
  }
  SelectObject(gas_dc_, old_bmp);
}

void Win32Renderer::DrawEffects(const World& world) {
  for (const Effect& e : world.effects()) {
    const double t = std::clamp(e.age / e.lifetime, 0.0, 1.0);
    // 颜色：子弹基色提亮一点，再随寿命淡入场地底色
    const COLORREF base =
        e.owner == Team::kRed ? kColorRedBullet : kColorBlueBullet;
    const COLORREF color =
        MixColor(MixColor(base, RGB(255, 255, 255), 0.25), kColorArena, t);

    switch (e.kind) {
      case EffectKind::kRing: {
        // 以受击球心为圆心扩散的圆环
        const int cx = ToScreenX(e.pos.x);
        const int cy = ToScreenY(e.pos.y);
        const int r = ScaleLength(e.value + 60.0 * t);
        const HPEN pen = CreatePen(PS_SOLID, 4, color);
        const HGDIOBJ old_pen = SelectObject(mem_dc_, pen);
        const HGDIOBJ old_brush =
            SelectObject(mem_dc_, GetStockObject(NULL_BRUSH));
        Ellipse(mem_dc_, cx - r, cy - r, cx + r, cy + r);
        SelectObject(mem_dc_, old_pen);
        SelectObject(mem_dc_, old_brush);
        DeleteObject(pen);
        break;
      }
      case EffectKind::kSpark: {
        // 飞溅火花：小圆点
        const int cx = ToScreenX(e.pos.x);
        const int cy = ToScreenY(e.pos.y);
        const int r = std::max(2, ScaleLength(e.value));
        const HBRUSH brush = CreateSolidBrush(color);
        const HGDIOBJ old_pen = SelectObject(mem_dc_, GetStockObject(NULL_PEN));
        const HGDIOBJ old_brush = SelectObject(mem_dc_, brush);
        Ellipse(mem_dc_, cx - r, cy - r, cx + r, cy + r);
        SelectObject(mem_dc_, old_pen);
        SelectObject(mem_dc_, old_brush);
        DeleteObject(brush);
        break;
      }
      case EffectKind::kDamageNumber: {
        // 上浮的伤害数字，如 "-20"
        wchar_t text[16];
        std::swprintf(text, 16, L"-%.0f", e.value);
        const int len = static_cast<int>(std::wcslen(text));
        const HGDIOBJ old_font = SelectObject(mem_dc_, font_damage_);
        SetBkMode(mem_dc_, TRANSPARENT);
        SetTextColor(mem_dc_, color);
        SIZE size{};
        GetTextExtentPoint32W(mem_dc_, text, len, &size);
        TextOutW(mem_dc_, ToScreenX(e.pos.x) - size.cx / 2,
                 ToScreenY(e.pos.y) - size.cy / 2, text, len);
        SelectObject(mem_dc_, old_font);
        break;
      }
    }
  }
}

void Win32Renderer::DrawHpBar(int x, int y, int width, int height,
                              double ratio, HBRUSH fill_brush) {
  const RECT back{x, y, x + width, y + height};
  FillRect(mem_dc_, &back, brush_hp_back_);
  ratio = std::clamp(ratio, 0.0, 1.0);
  if (ratio > 0.0) {
    const RECT fill{x, y, x + static_cast<int>(std::lround(width * ratio)),
                    y + height};
    FillRect(mem_dc_, &fill, fill_brush);
  }
}

void Win32Renderer::DrawHud(const World& world) {
  const HGDIOBJ old_font = SelectObject(mem_dc_, font_small_);
  SetBkMode(mem_dc_, TRANSPARENT);

  const Ball& red = world.red();
  const Ball& blue = world.blue();
  const double red_hp = std::max(0.0, red.hp);
  const double blue_hp = std::max(0.0, blue.hp);

  wchar_t text[64];

  // —— 左：红方 ——
  wchar_t red_title[48];
  std::swprintf(red_title, 48, L"红 · %s",
                AttackKindWideName(world.red().attack));
  DrawTextLine(kHudMargin, 8, kColorRed, red_title);
  std::swprintf(text, 64, L"HP %.0f / %.0f", red_hp, kBallHp);
  DrawTextLine(kHudMargin + 110, 8, kColorText, text);
  DrawHpBar(kHudMargin, kHpBarTop, kHpBarWidth, kHpBarHeight,
            red_hp / kBallHp, brush_red_);

  // —— 右：蓝方（右对齐）——
  wchar_t blue_title[48];
  std::swprintf(blue_title, 48, L"蓝 · %s",
                AttackKindWideName(world.blue().attack));
  const int title_w = TextWidth(blue_title);
  DrawTextLine(kClientWidth - kHudMargin - 110 - title_w, 8, kColorBlue,
               blue_title);
  std::swprintf(text, 64, L"HP %.0f / %.0f", blue_hp, kBallHp);
  const int hp_w = TextWidth(text);
  DrawTextLine(kClientWidth - kHudMargin - hp_w, 8, kColorText, text);
  DrawHpBar(kClientWidth - kHudMargin - kHpBarWidth, kHpBarTop, kHpBarWidth,
            kHpBarHeight, blue_hp / kBallHp, brush_blue_);

  // —— 中：对局时间（seed 只写日志，不显示在画面）——
  std::swprintf(text, 64, L"%.1f / %.0f s", world.elapsed_time(),
                kMaxMatchTime);
  DrawCenteredText(16, kColorText, text);

  SelectObject(mem_dc_, old_font);
}

void Win32Renderer::DrawEndOverlay(const World& world) {
  const RECT arena{kArenaLeft, kArenaTop, kArenaLeft + kArenaPixel,
                   kArenaTop + kArenaPixel};
  FillRect(mem_dc_, &arena, brush_overlay_);
  SetBkMode(mem_dc_, TRANSPARENT);

  // 结束标题按「球种」命名（如「狙击球 获胜！」），而不是红/蓝阵营
  wchar_t title[64] = L"平局！";
  COLORREF title_color = kColorText;
  if (world.state() == MatchState::kRedWin) {
    std::swprintf(title, 64, L"%s球 获胜！",
                  AttackKindWideName(world.red().attack));
    title_color = kColorRed;
  } else if (world.state() == MatchState::kBlueWin) {
    std::swprintf(title, 64, L"%s球 获胜！",
                  AttackKindWideName(world.blue().attack));
    title_color = kColorBlue;
  }

  const HGDIOBJ old_font = SelectObject(mem_dc_, font_big_);
  SetTextColor(mem_dc_, title_color);
  RECT title_rect{arena.left, kArenaTop + 250, arena.right,
                  kArenaTop + 380};
  DrawTextW(mem_dc_, title, -1, &title_rect,
            DT_CENTER | DT_VCENTER | DT_SINGLELINE);

  SelectObject(mem_dc_, font_small_);
  SetTextColor(mem_dc_, kColorText);
  RECT hint_rect{arena.left, kArenaTop + 420, arena.right,
                 kArenaTop + 452};
  DrawTextW(mem_dc_, L"按 R 重开 · 按 Esc 退出", -1, &hint_rect,
            DT_CENTER | DT_VCENTER | DT_SINGLELINE);

  SelectObject(mem_dc_, old_font);
}

void Win32Renderer::DrawTextLine(int x, int y, COLORREF color,
                                 const wchar_t* text) {
  SetTextColor(mem_dc_, color);
  TextOutW(mem_dc_, x, y, text, static_cast<int>(std::wcslen(text)));
}

int Win32Renderer::TextWidth(const wchar_t* text) const {
  SIZE size{};
  GetTextExtentPoint32W(mem_dc_, text, static_cast<int>(std::wcslen(text)),
                        &size);
  return size.cx;
}

void Win32Renderer::DrawCenteredText(int y, COLORREF color,
                                     const wchar_t* text) {
  const int x = (kClientWidth - TextWidth(text)) / 2;
  DrawTextLine(x, y, color, text);
}

void Win32Renderer::Present() {
  HDC dc = GetDC(hwnd_);
  if (dc) {
    BitBlt(dc, 0, 0, kClientWidth, kClientHeight, mem_dc_, 0, 0, SRCCOPY);
    ReleaseDC(hwnd_, dc);
  }
}

}  // namespace

std::unique_ptr<Renderer> CreateWin32Renderer() {
  SetProcessDPIAware();  // 高分屏下保持清晰（失败也无妨）
  auto renderer = std::make_unique<Win32Renderer>();
  if (!renderer->Init()) return nullptr;
  return renderer;
}

}  // namespace ball_fight
