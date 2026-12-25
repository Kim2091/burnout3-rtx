//! remixfx effect.id      = b3_lens_drops
//! remixfx effect.name    = Burnout 3: Rain on the Lens
//! remixfx effect.domain  = display
//! remixfx effect.enabled = true

// The port's rain drops on the lens (remaster-features section 38, shaders/drops.frag), over the picture before the
// HUD: each drop a small dome of water showing the scene behind it flipped and magnified, a darker rim and a soft
// highlight, blended by its age's fade. The drops' places, sizes and fades come from the game every frame
// (src/b3gfx/b3gfx_remix_fx.h, keys __b3.drops.*). Changes from the SDL shader: the drop reads the finished picture,
// so it does not grade it again (the tonemapper's grading applies), and the night's clearer drops are gone (the SDL
// copy lacked the night's lights; Remix's picture has them). Frame units: frame = display x Frame Scale.

//! remixfx param.category          = Game values (set by the game every frame)
//! remixfx param.count             = int 0 [0..24]
//! remixfx param.count.gameValue   = __b3.drops.count
//! remixfx param.aspect            = float 1.777 [0.1..10] step 0.001
//! remixfx param.aspect.gameValue  = __b3.drops.aspect
//! remixfx param.category          = Look
//! remixfx param.frameScale        = float 0.5 [0.05..1] step 0.01
//! remixfx param.frameScale.label  = Frame Scale
//! remixfx param.frameScale.tooltip = The picture is read as frame = display x this, as the game's present doubles its frame.
//! remixfx param.strength          = float 1 [0..2] step 0.01
//! remixfx param.strength.label    = Strength
//! remixfx param.strength.tooltip  = Multiplies each drop's opacity.
//! remixfx param.category          = Game values: the drops
//! remixfx param.d0 = float4 0 0 0 0 [-10..10] step 0.001
//! remixfx param.d0.gameValue = __b3.drops.d0
//! remixfx param.d1 = float4 0 0 0 0 [-10..10] step 0.001
//! remixfx param.d1.gameValue = __b3.drops.d1
//! remixfx param.d2 = float4 0 0 0 0 [-10..10] step 0.001
//! remixfx param.d2.gameValue = __b3.drops.d2
//! remixfx param.d3 = float4 0 0 0 0 [-10..10] step 0.001
//! remixfx param.d3.gameValue = __b3.drops.d3
//! remixfx param.d4 = float4 0 0 0 0 [-10..10] step 0.001
//! remixfx param.d4.gameValue = __b3.drops.d4
//! remixfx param.d5 = float4 0 0 0 0 [-10..10] step 0.001
//! remixfx param.d5.gameValue = __b3.drops.d5
//! remixfx param.d6 = float4 0 0 0 0 [-10..10] step 0.001
//! remixfx param.d6.gameValue = __b3.drops.d6
//! remixfx param.d7 = float4 0 0 0 0 [-10..10] step 0.001
//! remixfx param.d7.gameValue = __b3.drops.d7
//! remixfx param.d8 = float4 0 0 0 0 [-10..10] step 0.001
//! remixfx param.d8.gameValue = __b3.drops.d8
//! remixfx param.d9 = float4 0 0 0 0 [-10..10] step 0.001
//! remixfx param.d9.gameValue = __b3.drops.d9
//! remixfx param.d10 = float4 0 0 0 0 [-10..10] step 0.001
//! remixfx param.d10.gameValue = __b3.drops.d10
//! remixfx param.d11 = float4 0 0 0 0 [-10..10] step 0.001
//! remixfx param.d11.gameValue = __b3.drops.d11
//! remixfx param.d12 = float4 0 0 0 0 [-10..10] step 0.001
//! remixfx param.d12.gameValue = __b3.drops.d12
//! remixfx param.d13 = float4 0 0 0 0 [-10..10] step 0.001
//! remixfx param.d13.gameValue = __b3.drops.d13
//! remixfx param.d14 = float4 0 0 0 0 [-10..10] step 0.001
//! remixfx param.d14.gameValue = __b3.drops.d14
//! remixfx param.d15 = float4 0 0 0 0 [-10..10] step 0.001
//! remixfx param.d15.gameValue = __b3.drops.d15
//! remixfx param.d16 = float4 0 0 0 0 [-10..10] step 0.001
//! remixfx param.d16.gameValue = __b3.drops.d16
//! remixfx param.d17 = float4 0 0 0 0 [-10..10] step 0.001
//! remixfx param.d17.gameValue = __b3.drops.d17
//! remixfx param.d18 = float4 0 0 0 0 [-10..10] step 0.001
//! remixfx param.d18.gameValue = __b3.drops.d18
//! remixfx param.d19 = float4 0 0 0 0 [-10..10] step 0.001
//! remixfx param.d19.gameValue = __b3.drops.d19
//! remixfx param.d20 = float4 0 0 0 0 [-10..10] step 0.001
//! remixfx param.d20.gameValue = __b3.drops.d20
//! remixfx param.d21 = float4 0 0 0 0 [-10..10] step 0.001
//! remixfx param.d21.gameValue = __b3.drops.d21
//! remixfx param.d22 = float4 0 0 0 0 [-10..10] step 0.001
//! remixfx param.d22.gameValue = __b3.drops.d22
//! remixfx param.d23 = float4 0 0 0 0 [-10..10] step 0.001
//! remixfx param.d23.gameValue = __b3.drops.d23

static const uint kCount = 0u;
static const uint kAspect = 1u;
static const uint kFrameScale = 2u;
static const uint kStrength = 3u;
static const uint kDrop = 4u;        // 24 x 4: centre uv (xy), radius (uv of the height), alpha
static const uint kMaxDrops = 24u;

//! remixfx pass.composite = entry compositeMain over output write output

#include "remixfx_bindings.slangh"

[shader("compute")]
[numthreads(8, 8, 1)]
void compositeMain(uint2 pixel : SV_DispatchThreadID) {
  if (any(pixel >= cb.imageSize)) return;
  const float2 uv = (float2(pixel) + 0.5f) * cb.invImageSize;
  const float4 src = InputColor.SampleLevel(uv, 0.0f);
  OutputColor[pixel] = src;
  const uint n = min(uint(max(remixFxParamInt(kCount), 0)), kMaxDrops);
  if (n == 0u) return;
  const float scale = remixFxParam(kFrameScale);
  const float asp = remixFxParam(kAspect);
  for (uint i = 0u; i < n; ++i) {
    const float4 q = remixFxParam4(kDrop + 4u * i);
    const float2 p = (uv - q.xy) * float2(asp, 1.0f);
    const float l = length(p) / max(q.z, 1e-4f);
    if (l >= 1.0f) continue;
    const float h = sqrt(max(1.0f - l * l, 0.0f));                    // the dome's height
    const float2 ruv = q.xy - (uv - q.xy) * (1.4f + 1.2f * h);         // the scene round the drop, flipped and magnified
    // (a third of the scene right behind the drop, unrefracted: a drop over a dark road at night is not a black ball)
    float3 c = lerp(InputColor.SampleLevel(clamp(ruv, 0.002f, 0.998f), 0.0f).rgb, src.rgb, 0.35f) * scale * 0.9f;
    c *= lerp(0.7f, 1.0f, smoothstep(0.0f, 0.55f, h));                   // the rim darker (light bent away)
    const float3 nrm = normalize(float3(p / max(q.z, 1e-4f), h + 0.15f));
    const float spec = pow(max(dot(nrm, normalize(float3(-0.45f, 0.6f, 0.66f))), 0.0f), 24.0f);
    c += 0.32f * spec;
    const float alpha = saturate(q.w * (1.0f - smoothstep(0.82f, 1.0f, l)) * remixFxParam(kStrength));
    OutputColor[pixel] = float4(lerp(src.rgb * scale, c, alpha) / scale, src.a);
    return;   // (the first drop listed wins where two overlap)
  }
}
