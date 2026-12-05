#include "./shared.h"

// ---------------------------------------------------------------------------
// Vanilla transcriptions
//
// Each function below is transcribed from the decompiled original in
// renodx-dev/dump, in the same operation order, so the result is bit-identical
// rather than merely algebraically equal. Source line numbers are cited so the
// transcription can be re-checked against a fresh dump.
// ---------------------------------------------------------------------------

// dump/0x268BAB6D.ps_5_0.hlsl:31-44
// White balance tint plus the sub-1000K fade back to neutral.
float3 VanillaWhiteBalanceTint(float kelvin) {
  float3 tint;
  if (6500.f >= kelvin) {  // r0.y = cmp(6500 >= cb0[1].y)
    // r1 = kelvin + (0, 1669.58032, 2575.28271)
    // r2 = (0, -2902.19556, -8257.7998)
    // base = (1, 1.33026743, 1.89937544)
    tint.r = 1.f;  // 0 / kelvin is exactly 0, so this reduces to base.r
    tint.g = -2902.19556f / (kelvin + 1669.58032f) + 1.33026743f;
    tint.b = -8257.79980f / (kelvin + 2575.28271f) + 1.89937544f;
  } else {
    // r1 = kelvin + (-2666.34741, -2173.10132, 2575.28271)
    // r2 = (1745.04248, 1216.61682, -8257.7998)
    // base = (0.509953916, 0.703812003, 1.89937544)
    tint.r = 1745.04248f / (kelvin - 2666.34741f) + 0.509953916f;
    tint.g = 1216.61682f / (kelvin - 2173.10132f) + 0.703812003f;
    tint.b = -8257.79980f / (kelvin + 2575.28271f) + 1.89937544f;
  }
  tint = saturate(tint);

  // r0.x = saturate(-0.001 * (cb0[1].y - 1000))
  // r0.y = r0.x * -2 + 3
  // r0.x = r0.y * (r0.x * r0.x)
  // r0.xyz = r0.x * (1 - tint) + tint
  const float fade_in = saturate(-0.001f * (kelvin - 1000.f));
  const float fade = (fade_in * -2.f + 3.f) * (fade_in * fade_in);
  return tint + fade * (1.f - tint);
}

// dump/0x268BAB6D.ps_5_0.hlsl:71-75
// r1 = saturate(r0); r2 = r1 * -2 + 3; r1 = r1 * r1
// r1 = r2 * r1 + -r0; r0 = cb0[0].w * r1 + r0
float3 VanillaSoftClip(float3 color, float strength) {
  const float3 clipped = saturate(color);
  const float3 curve = (clipped * -2.f + 3.f) * (clipped * clipped) + (-color);
  return strength * curve + color;
}

// The dump uses two different luma weight sets and they are not
// interchangeable. Lines 64/66 weight with the rounded BT709 constants, line 76
// with a slightly different set. Sharing one helper for both breaks
// bit-exactness, so both are transcribed separately.
float VanillaWhiteBalanceLuma(float3 color) {  // line 64, 66
  return dot(color, float3(0.212599993f, 0.715200007f, 0.0722000003f));
}

float VanillaSaturationLuma(float3 color) {  // line 76
  return dot(color, float3(0.212500006f, 0.715399981f, 0.0720999986f));
}

// ---------------------------------------------------------------------------
// extended-vanilla curve
//
// Skill reference: handle-sdr-tonemap-lut, strategy `extended-vanilla`
// ("preserve an analytic vanilla curve shape above SDR range"), with the pivot
// taken from Step 5, "prefer analytic second-derivative inflection".
//
// 0x3E36DA5B's display transform is written out in full in the shader, so the
// shape is analytic and nothing has to be sampled or hardcoded:
//
//   V(x) = (A x + B) x / (x (C x + D) + E)
//
// with A..D = cb0[0].xyzw and E = cb0[1].x. Both derivatives are closed form,
// which is why the inflection can be solved instead of guessed.
// ---------------------------------------------------------------------------

float3 VanillaCurve(float3 x, float A, float B, float C, float D, float E) {
  float3 numerator = (A * x + B) * x;
  float3 denominator = x * (C * x + D) + E;
  return numerator / denominator;
}

// V'(x) = (k x^2 + 2AE x + BE) / (C x^2 + D x + E)^2, k = AD - BC
float3 VanillaCurveSlope(float3 x, float A, float B, float C, float D, float E) {
  const float k = A * D - B * C;
  const float3 denominator = x * (C * x + D) + E;
  return (k * x * x + (2.f * A * E) * x + (B * E)) / (denominator * denominator);
}

// Sign of V''(x). The (positive) denominator W^3 is dropped, so this is V''
// times a positive scalar:
//   V'' = ( -Ck x^3 - 3CAE x^2 + (kE - AED - 2CBE) x + E(AE - BD) ) / W^3
float VanillaCurveCurvatureSign(float x, float A, float B, float C, float D, float E) {
  const float k = A * D - B * C;
  const float x2 = x * x;
  return -C * k * x2 * x
         - 3.f * C * A * E * x2
         + (k * E - A * E * D - 2.f * C * B * E) * x
         + E * (A * E - B * D);
}

// Peak velocity point, i.e. the positive root of V''. This curve family has at
// most one sign change above zero, so a bracketed bisection is exact and cannot
// diverge the way Newton can when cb0 carries unusual constants. 18 steps puts
// the result far below one 8-bit step.
float VanillaCurveInflection(float A, float B, float C, float D, float E) {
  if (VanillaCurveCurvatureSign(0.f, A, B, C, D, E) <= 0.f) {
    return 0.f;  // concave from the origin: no toe to preserve, extend from zero
  }
  float low = 0.f;
  float high = 2.f;
  if (VanillaCurveCurvatureSign(high, A, B, C, D, E) > 0.f) return high;
  [unroll]
  for (int i = 0; i < 18; ++i) {
    const float mid = 0.5f * (low + high);
    if (VanillaCurveCurvatureSign(mid, A, B, C, D, E) > 0.f) {
      low = mid;
    } else {
      high = mid;
    }
  }
  return 0.5f * (low + high);
}

// Identical to the original curve up to the inflection, tangent line above it.
// C1 continuous by construction, so there is no seam, and it grows without
// bound instead of asymptoting to A/C.
float3 VanillaCurveExtended(float3 x, float A, float B, float C, float D, float E) {
  const float pivot = VanillaCurveInflection(A, B, C, D, E);
  const float3 pivot3 = float3(pivot, pivot, pivot);
  const float3 anchor = VanillaCurve(pivot3, A, B, C, D, E);
  const float3 slope = VanillaCurveSlope(pivot3, A, B, C, D, E);
  // Branchless select. At x == pivot the two sides agree exactly, so the
  // transition is continuous as well as C1.
  const float3 curve = VanillaCurve(x, A, B, C, D, E);
  const float3 extension = anchor + slope * (x - pivot3);
  return lerp(curve, extension, step(pivot3, x));
}
