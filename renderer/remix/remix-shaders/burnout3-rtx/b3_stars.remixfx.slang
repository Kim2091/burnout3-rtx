//! remixfx effect.id      = b3_stars
//! remixfx effect.name    = Burnout 3: Night Stars
//! remixfx effect.domain  = display
//! remixfx effect.enabled = true

// The night race's stars as the game draws them (shaders/night.frag, the night sky's mode 1; remaster-features section
// 17): one candidate per cell of a grid on the view ray (190 cells per unit: about 0.3 degree), 22 % of the cells hold a
// star, kept away from the cell's edges so none is cut, its brightness 0.1 + 0.9 r^4 x the night's star level, a disc
// one pixel across (at least 2.5e-4 rad), white to warm; faded near the horizon and inside the moon's halo, none on
// clouds. Added where Remix's primary ray hit nothing (the sky). NUMOS's own stars are the real catalogue (about 25,700
// stars at their real brightness): a display shows only a few hundred of them, where the game's sky shows thousands,
// and their gain also lifts the Milky Way and the starlight on the sky, which turned the night sky grey (remix-87). So the
// backend turns NUMOS's stars off while this effect draws the game's (B3_REMIX_GAME_STARS).
// Changes from night.frag: its "clear sky" test read the day sky under the night grade (blue: stars); here the picture
// is the night sky itself, so only the cloud test stays, on the night sky's own (dim) levels. Frame units: frame =
// display x Frame Scale, as the sun glare.

//! remixfx param.category         = Game values (set by the game every frame)
//! remixfx param.on               = bool false
//! remixfx param.on.gameValue     = __b3.stars.on
//! remixfx param.level            = float 0 [0..8] step 0.001
//! remixfx param.level.gameValue  = __b3.stars.level
//! remixfx param.right            = float4 1 0 0 1 [-1000..1000] step 0.001
//! remixfx param.right.gameValue  = __b3.stars.right
//! remixfx param.up               = float4 0 1 0 1 [-1000..1000] step 0.001
//! remixfx param.up.gameValue     = __b3.stars.up
//! remixfx param.fwd              = float4 0 0 1 0 [-1..1] step 0.001
//! remixfx param.fwd.gameValue    = __b3.stars.fwd
//! remixfx param.moon             = float4 0 1 0 0 [-1..1] step 0.0001
//! remixfx param.moon.gameValue   = __b3.stars.moon
//! remixfx param.category         = Look
//! remixfx param.frameScale       = float 0.5 [0.05..1] step 0.01
//! remixfx param.frameScale.label = Frame Scale
//! remixfx param.frameScale.tooltip = The picture is read as frame = display x this, as the game's present doubles its frame.
//! remixfx param.strength         = float 1 [0..4] step 0.01
//! remixfx param.strength.label   = Strength
//! remixfx param.strength.tooltip = Multiplies the stars the game adds.

static const uint kOn = 0u;
static const uint kLevel = 1u;
static const uint kRight = 2u;       // 4: xyz, 1 / tan of the half angle across
static const uint kUp = 6u;          // 4: xyz, 1 / tan of the half angle up
static const uint kFwd = 10u;        // 4: xyz
static const uint kMoon = 14u;       // 4: towards the moon (xyz), the disc's angular radius (0: no moon)
static const uint kFrameScale = 18u;
static const uint kStrength = 19u;

//! remixfx pass.composite = entry compositeMain over output write output

#include "remixfx_bindings.slangh"

// d3dhash (shaders/hash.glsl): PCG3D on the integer cell, exact on every GPU
uint3 hashPcg3d(uint3 v) {
  v = v * 1664525u + 1013904223u;
  v.x += v.y * v.z;
  v.y += v.z * v.x;
  v.z += v.x * v.y;
  v ^= v >> 16u;
  v.x += v.y * v.z;
  v.y += v.z * v.x;
  v.z += v.x * v.y;
  return v;
}
float3 hash3s(float3 cell, uint stream) {
  const uint3 h = hashPcg3d(uint3(int3(cell)) + stream * uint3(0x9E3779B9u, 0x7F4A7C15u, 0x85EBCA6Bu));
  return float3(h >> 8u) * (1.0f / 16777216.0f);
}

float luma(float3 c) { return dot(c, float3(0.299f, 0.587f, 0.114f)); }

bool isSky(float2 uv) {
  if (!remixFxHasInput(REMIXFX_INPUT_LINEAR_DEPTH)) return true;
  const float miss = abs(remixFxFrame.linearDepthMissValue);
  const float z = abs(remixFxLoadLinearDepth(uv));
  return (miss > 0.0f && z >= miss * 0.999f) || !isfinite(z);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void compositeMain(uint2 pixel : SV_DispatchThreadID) {
  if (any(pixel >= cb.imageSize)) return;
  const float2 uv = (float2(pixel) + 0.5f) * cb.invImageSize;
  const float4 src = InputColor.SampleLevel(uv, 0.0f);
  const float level = remixFxParam(kLevel) * remixFxParam(kStrength);
  if (!remixFxParamBool(kOn) || !(level > 0.0f) || !isSky(uv)) {
    OutputColor[pixel] = src;
    return;
  }
  const float scale = remixFxParam(kFrameScale);
  const float3 c = src.rgb * scale;   // the night sky here, frame units
  // the view ray through this pixel (the camera the backend sends Remix, in the game's world: y up)
  const float4 rt = remixFxParam4(kRight), upv = remixFxParam4(kUp);
  const float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
  const float3 d = normalize(remixFxParam3(kFwd) + rt.xyz * (ndc.x / max(rt.w, 1e-4f)) + upv.xyz * (ndc.y / max(upv.w, 1e-4f)));
  const float pix = 2.0f / max(upv.w * float(cb.imageSize.y), 1e-4f);   // a pixel's angle (rad)
  const float up = d.y;
  float3 add = 0.0f;
  if (up > 0.02f) {
    const float N = 190.0f;
    const float3 cell = floor(d * N);
    const float3 r = hash3s(cell, 0u);
    if (r.x > 0.78f) {
      const float3 s = normalize(cell + 0.5f + 0.8f * (hash3s(cell, 1u) - 0.5f));
      const float3 fs = frac(s * N);
      if (all(fs > 0.2f) && all(fs < 0.8f) && all(floor(s * N) == cell)) {
        const float da = length(cross(d, s));
        const float size = max(pix * 0.9f, 2.5e-4f);
        const float star = (1.0f - smoothstep(0.0f, size, da)) * (0.1f + 0.9f * r.y * r.y * r.y * r.y);
        // clouds: pale and brighter than the clear night sky (night.frag's test, on the night sky's levels)
        const float sat = (max(max(c.r, c.g), c.b) - min(min(c.r, c.g), c.b)) / max(max(max(c.r, c.g), c.b), 1e-3f);
        const float cloud = (1.0f - smoothstep(0.08f, 0.3f, sat)) * smoothstep(0.05f, 0.15f, luma(c));
        float keep = smoothstep(0.02f, 0.15f, up) * (1.0f - cloud);
        const float4 moon = remixFxParam4(kMoon);
        if (moon.w > 0.0f) {
          const float ang = acos(clamp(dot(d, normalize(moon.xyz)), -1.0f, 1.0f));
          keep *= smoothstep(moon.w * 3.0f, moon.w * 9.0f, ang);
        }
        add = level * star * keep * lerp(float3(0.85f, 0.9f, 1.0f), float3(1.0f, 0.93f, 0.85f), r.z);
      }
    }
  }
  OutputColor[pixel] = float4((c + add) / scale, src.a);
}
