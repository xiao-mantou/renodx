#include "./shared.h"

// Neil Bartlett / Tanner Helland blackbody approximation (vanilla white balance)
float3 BlackbodyTint(float kelvin)
{
  float3 c;
  if (kelvin <= 6500.0)
  {
    c.r = 1.0;
    c.g = -2902.19556 / (kelvin + 1669.58032) + 1.33026743;
    c.b = -8257.79980 / (kelvin + 2575.28271) + 1.89937544;
  }
  else
  {
    c.r =  1745.04248 / (kelvin - 2666.34741) + 0.509953916;
    c.g =  1216.61682 / (kelvin - 2173.10132) + 0.703812003;
    c.b = -8257.79980 / (kelvin + 2575.28271) + 1.89937544;
  }
  c = saturate(c);

  // below 1000K the tint is faded back out to neutral
  float fade = saturate(-0.001 * (kelvin - 1000.0));
  fade = fade * fade * (3.0 - 2.0 * fade);
  return lerp(c, 1.0, fade);
}

float3 softclip(float3 color, float strength) {
    float3 clipped = saturate(color);
    clipped = clipped * clipped * (3.0 - 2.0 * clipped);
    return lerp(color, clipped, strength);
}

// The original 0x268BAB6D weights luminance with these exact constants. BT709's
// 0.2126/0.7152/0.0722 differ in the fourth decimal, which is enough to break a
// pixel-exact vanilla comparison, so keep the vanilla numbers.
float VanillaLuma(float3 color) {
  return dot(color, float3(0.2125f, 0.7154f, 0.0721f));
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
