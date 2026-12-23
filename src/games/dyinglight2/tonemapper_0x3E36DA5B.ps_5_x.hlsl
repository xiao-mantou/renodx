#include "./shared.h"
#include "./common.hlsl"

// ---- Created with 3Dmigoto v1.3.16 on Wed Jul 22 13:25:57 2026
Texture2D<float4> t1 : register(t1);
Texture2D<float4> t0 : register(t0);
SamplerState s0_s : register(s0);

cbuffer cb0 : register(b0)
{
  float4 cb0[2];
}




// 3Dmigoto declarations
#define cmp -

// 5x7 pixel glyphs (bit 4..0 = column 0..4 from the left, 1 = lit).
// k = 0..9 digits, 10 = '.', 11 = 'E'.
uint AeDebugGlyph(int glyph, int row) {
  const int k = clamp(glyph, 0, 11);
  const int r = clamp(row, 0, 6);
  const uint patterns[12][7] = {
      {14, 17, 17, 17, 17, 17, 14},  // 0
      {4, 12, 4, 4, 4, 4, 14},       // 1
      {14, 17, 1, 14, 16, 16, 31},   // 2
      {14, 17, 1, 14, 1, 17, 14},    // 3
      {17, 17, 17, 31, 1, 1, 1},     // 4
      {31, 16, 16, 30, 1, 17, 14},   // 5
      {14, 16, 16, 30, 17, 17, 14},  // 6
      {31, 1, 2, 4, 8, 8, 8},        // 7
      {14, 17, 17, 14, 17, 17, 14},  // 8
      {14, 17, 17, 15, 1, 1, 14},    // 9
      {0, 0, 0, 0, 0, 12, 12},       // .
      {31, 16, 16, 30, 16, 16, 31},  // E
  };
  return patterns[k][r];
}

// Draws "E" + up to 2 integer digits + "." + 2 decimal digits (e.g. E0.85,
// E12.34) into the top-left corner using 5x7 glyphs on a dark chip.
bool DrawAeOverlay(float2 uv, float exposure, out float3 overlay_color) {
  const float2 chip0 = float2(0.015f, 0.015f);
  const float2 chip1 = float2(0.215f, 0.062f);
  if (uv.x < chip0.x || uv.x > chip1.x || uv.y < chip0.y || uv.y > chip1.y) {
    overlay_color = 0.f;
    return false;
  }

  const float clamped = clamp(isfinite(exposure) ? exposure : 0.f, 0.f, 99.99f);
  const int scaled = (int)(clamped * 100.f + 0.5f);
  const int whole = scaled / 100;
  const int frac = scaled % 100;
  const int d_tens = whole / 10;
  const int d_ones = whole % 10;
  const int d_tenths = frac / 10;
  const int d_hundredths = frac % 10;

  const int glyphs[6] = {
      11,
      d_tens > 0 ? d_tens : -1,
      d_ones,
      10,
      d_tenths,
      d_hundredths,
  };

  const float cell_x = 0.0052f;
  const float cell_y = 0.0052f;
  const float pad_x = 0.008f;
  const float pad_y = 0.0055f;
  const float step_x = 5.f * cell_x + 0.0055f;

  float cursor_x = chip0.x + pad_x;
  [unroll]
  for (int i = 0; i < 6; ++i) {
    if (glyphs[i] < 0) continue;
    const float x0 = cursor_x;
    const float x1 = x0 + 5.f * cell_x;
    const float y0 = chip0.y + pad_y;
    const float y1 = y0 + 7.f * cell_y;
    cursor_x += step_x;
    if (uv.x < x0 || uv.x >= x1 || uv.y < y0 || uv.y >= y1) continue;
    const int col = clamp((int)((uv.x - x0) / cell_x), 0, 4);
    const int row = clamp((int)((uv.y - y0) / cell_y), 0, 6);
    if (((AeDebugGlyph(glyphs[i], row) >> (4 - col)) & 1u) != 0u) {
      overlay_color = float3(1.f, 1.f, 1.f);
      return true;
    }
  }

  overlay_color = float3(0.02f, 0.02f, 0.02f);
  return true;
}

void main(
  float4 v0 : SV_POSITION0,
  linear noperspective float2 v1 : TEXCOORD0,
  out float4 o0 : SV_TARGET0)
{
  const float exposure = t1.SampleLevel(s0_s, float2(0, 0), 0).x;
  const float4 source = t0.SampleLevel(s0_s, v1.xy, 0);
  const float3 exposed = 0.6f * (source.xyz * exposure);
  o0.w = source.w;

  // cb0[0].x..w and cb0[1].x are the five constants of the vanilla display
  // transform. The shader writes the shape out in full, so the curve is
  // analytic and both derivatives are closed form (see common.hlsl).
  const float A = cb0[0].x;
  const float B = cb0[0].y;
  const float C = cb0[0].z;
  const float D = cb0[0].w;
  const float E = cb0[1].x;

  if (RENODX_TONE_MAP_TYPE == 0.f) {
    // Vanilla, expression for expression. The original ends with
    // `saturate(r1.xyz / r0.xyz)`, which clips both ends; keeping it is what
    // makes this mode match the game, and it also emulates the RGBA8U write
    // clamp that the resource upgrade removed.
    o0.xyz = saturate(VanillaCurve(exposed, A, B, C, D, E));
  } else {
    // extended-vanilla: the curve is untouched up to its inflection and the
    // tangent line continues above it, so highlights stop being compressed
    // toward A/C. The lower bound stays because the original saturate clipped
    // negatives too, and a negative value would address the LUT in
    // 0x268BAB6D below zero. Only the upper bound is released.
    o0.xyz = max(0.f, VanillaCurveExtended(exposed, A, B, C, D, E));
  }

  if (CUSTOM_SHOW_AE >= 0.5f) {
    float3 overlay_color;
    if (DrawAeOverlay(v1.xy, exposure, overlay_color)) {
      o0.xyz = overlay_color;
    }
  }
  return;
}
