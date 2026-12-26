#pragma once

#include <cmath>

namespace ball_fight {

// 二维向量（屏幕坐标系：x 向右、y 向下）。
struct Vec2 {
  double x = 0.0;
  double y = 0.0;
};

inline Vec2 operator+(Vec2 a, Vec2 b) { return {a.x + b.x, a.y + b.y}; }
inline Vec2 operator-(Vec2 a, Vec2 b) { return {a.x - b.x, a.y - b.y}; }
inline Vec2 operator*(Vec2 v, double s) { return {v.x * s, v.y * s}; }
inline Vec2 operator*(double s, Vec2 v) { return {v.x * s, v.y * s}; }

inline double Dot(Vec2 a, Vec2 b) { return a.x * b.x + a.y * b.y; }
inline double Length(Vec2 v) { return std::sqrt(Dot(v, v)); }

// 单位方向向量（角度为弧度，0 指向 +x，增大为屏幕上的顺时针方向）。
inline Vec2 FromAngle(double radians) {
  return {std::cos(radians), std::sin(radians)};
}

}  // namespace ball_fight
