#pragma once

#include <memory>

namespace ball_fight {

class World;

// 渲染抽象接口：app 主循环只依赖该接口，不依赖具体窗口 API。
class Renderer {
 public:
  virtual ~Renderer() = default;

  // 处理窗口消息；返回 false 表示用户请求退出。
  virtual bool PumpMessages() = 0;

  // 是否按下了 R（请求重开）。读取后自动清零。
  virtual bool TakeRestartRequest() = 0;

  // 是否按下了 M（请求切换静音）。读取后自动清零。
  virtual bool TakeMuteToggle() = 0;

  // 把 world 的当前状态画到屏幕。
  virtual void Draw(const World& world) = 0;

  // 取后台缓冲当前帧（BGRA 像素、top-down、行跨度 stride 字节），供录像使用。
  // 不支持帧读取的实现返回 nullptr。
  virtual const void* FrameBits(int* width, int* height, int* stride) = 0;
};

// 创建 Win32 GDI 窗口渲染器；创建失败返回 nullptr。
std::unique_ptr<Renderer> CreateWin32Renderer();

}  // namespace ball_fight
