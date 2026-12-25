//! remixfx effect.id      = b3_zoom_blur
//! remixfx effect.name    = Burnout 3: Speed Blur
//! remixfx effect.domain  = display
//! remixfx effect.enabled = true

// The boost and crash blur, a modern one. The game's own (CB3RadialBlur::Render 0x2FA9A0, CB3DirectionalBlur::Render
// 0x426C10) laid three enlarged copies of the picture half and half over it, which shows as ghosts; that port is in this
// file's history. Here every pixel is averaged along one short line towards the point the car drives to, with samples at
// most 2.5 pixels apart, so there are no copies to see. The middle of the picture, where the car and the road ahead are,
// stays sharp; the streaks grow towards the edges. The game says when and how much (keys __b3.zoom.*, from the backend's
// src/b3gfx/b3gfx_remix_fx.h); mode 0 leaves the picture untouched.

//! remixfx param.category         = Game values (set by the game every frame)
//! remixfx param.mode             = int 0 [0..2]
//! remixfx param.mode.items       = Off | Directional (crash, camera) | Radial (boost)
//! remixfx param.mode.gameValue   = __b3.zoom.mode
//! remixfx param.centre           = float2 0.5 0.5 [-100..100] step 0.01
//! remixfx param.centre.gameValue = __b3.zoom.centre
//! remixfx param.amount           = float 0 [0..1] step 0.01
//! remixfx param.amount.gameValue = __b3.zoom.amount
//! remixfx param.category         = Look
//! remixfx param.strength         = float 1 [0..3] step 0.05
//! remixfx param.strength.label   = Strength
//! remixfx param.strength.tooltip = Length of the streaks. 0 turns the blur off.
//! remixfx param.boost            = float 0.03 [0..0.2] step 0.005
//! remixfx param.boost.label      = Boost Streaks
//! remixfx param.boost.tooltip    = Length of the streaks at the edge of the picture while boosting, as a share of the distance to the middle.
//! remixfx param.crash            = float 0.012 [0..0.1] step 0.002
//! remixfx param.crash.label      = Crash Streaks
//! remixfx param.crash.tooltip    = The same for crashes and fast camera moves.
//! remixfx param.clear            = float 0.35 [0..0.9] step 0.01
//! remixfx param.clear.label      = Sharp Middle
//! remixfx param.clear.tooltip    = Radius of the part in the middle that stays sharp, as a share of half the picture's height.

static const uint kMode = 0u;
static const uint kCentre = 1u;     // 2
static const uint kAmount = 3u;
static const uint kStrength = 4u;
static const uint kBoost = 5u;
static const uint kCrash = 6u;
static const uint kClear = 7u;

//! remixfx pass.composite = entry compositeMain over output write output

#include "remixfx_bindings.slangh"

[shader("compute")]
[numthreads(8, 8, 1)]
void compositeMain(uint2 pixel : SV_DispatchThreadID) {
  if (any(pixel >= cb.imageSize)) return;
  const float2 uv = (float2(pixel) + 0.5f) * cb.invImageSize;
  const float4 src = InputColor.SampleLevel(uv, 0.0f);
  const int mode = remixFxParamInt(kMode);
  const float amount = saturate(remixFxParam(kAmount)) * remixFxParam(kStrength);
  if (mode == 0 || amount <= 0.0f) {
    OutputColor[pixel] = src;
    return;
  }
  // the game's point can lie far outside the picture in a crash: held near the middle, so the streaks stay short lines
  const float2 centre = clamp(remixFxParam2(kCentre), float2(0.25f, 0.25f), float2(0.75f, 0.75f));
  const float2 size = float2(cb.imageSize);
  const float2 d = (uv - centre) * size;                          // pixels
  const float r = length(d) / (0.5f * size.y);                    // 1 = half the picture's height away
  const float edge = smoothstep(remixFxParam(kClear), 1.6f, r);
  const float2 streak = d * (mode == 2 ? remixFxParam(kBoost) : remixFxParam(kCrash)) * amount * edge;
  const float len = length(streak);
  if (len < 0.75f) {
    OutputColor[pixel] = src;
    return;
  }
  // squares: about linear light, so bright things leave bright streaks instead of grey ones
  const uint n = clamp(uint(ceil(len / 2.5f)), 2u, 40u);
  const float2 step = streak / float(n) * cb.invImageSize;
  const float2 first = uv - step * (0.5f * float(n - 1u));
  float3 sum = 0.0f;
  for (uint i = 0u; i < n; ++i) {
    const float3 c = max(InputColor.SampleLevel(first + step * float(i), 0.0f).rgb, 0.0f);
    sum += c * c;
  }
  OutputColor[pixel] = float4(sqrt(sum / float(n)), src.a);
}
