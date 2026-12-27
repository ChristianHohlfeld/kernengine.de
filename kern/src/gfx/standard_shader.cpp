#include <cstdio>

#include "kern/gfx/shader.h"
#include "environment.h"
#include "occlusion.h"
#include "atmosphere.h"

namespace kern {

const char* const kGlslToneMap = R"GLSL(
vec3 linearToSrgb(vec3 c) { return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c)); }
vec3 srgbToLinear(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c)); }
vec3 rrtOdt(vec3 v) {
  vec3 a = v * (v + 0.0245786) - 0.000090537;
  vec3 b = v * (0.983729 * v + 0.4329510) + 0.238081;
  return a / b;
}
// three.js r16x ACESFilmicToneMapping: exposure / 0.6, RRT+ODT fit.
vec3 acesFilmic(vec3 c) {
  const mat3 inM = mat3(vec3(0.59719, 0.07600, 0.02840), vec3(0.35458, 0.90834, 0.13383), vec3(0.04823, 0.01566, 0.83777));
  const mat3 outM = mat3(vec3(1.60475, -0.10208, -0.00327), vec3(-0.53108, 1.10813, -0.07276), vec3(-0.07367, -0.00605, 1.07602));
  c *= uExposure / 0.6;
  c = inM * c;
  c = rrtOdt(c);
  c = outM * c;
  return clamp(c, 0.0, 1.0);
}
// Colour grade on tone-mapped rgb: saturation, soft S-curve, warm highlights / cool shadows.
vec3 gradeColor(vec3 rgb) {
  float luma = dot(rgb, vec3(0.2126, 0.7152, 0.0722));
  rgb = mix(vec3(luma), rgb, 1.045);
  rgb = mix(rgb, rgb * rgb * (3.0 - 2.0 * rgb), 0.14);
  // Multiplicative split toning keeps black at zero and avoids a
  // constant blue pedestal on unilluminated or occluded materials.
  rgb *= mix(vec3(0.97, 1.0, 1.045), vec3(1.015, 1.0, 0.98), smoothstep(0.0, 0.55, luma));
  return rgb;
}
)GLSL";

namespace {

void append_hook(std::string& out, Span<ShaderExtension* const> extensions, const char* (ShaderExtension::*hook)() const) {
  for (ShaderExtension* e : extensions) {
    const char* code = (e->*hook)();
    if (!code || !*code) continue;
    out += "// --- ";
    out += e->name();
    out += "\n";
    out += code;
    out += "\n";
  }
}

constexpr const char* kVertexHead = R"GLSL(#version 300 es
precision highp float;
layout(location=0) in vec3 aPosition;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec3 aColor;
layout(location=3) in vec2 aUV;
layout(location=4) in vec4 iModel0;
layout(location=5) in vec4 iModel1;
layout(location=6) in vec4 iModel2;
layout(location=7) in vec4 iModel3;
layout(location=8) in vec4 iTint;
layout(location=9) in vec3 iNormal0;
layout(location=10) in vec3 iNormal1;
layout(location=11) in vec3 iNormal2;
layout(location=12) in vec4 aJoints;
layout(location=13) in vec4 aWeights;
)GLSL";

constexpr const char* kVertexUniforms = R"GLSL(
uniform int uSkinEnabled;
uniform mat4 uBones[32];
uniform mat4 uViewProjection;
out vec3 vWorld, vNormal, vColor;
out vec2 vUV;
out float vOpacity;
)GLSL";

constexpr const char* kVertexMainHead = R"GLSL(
void main() {
  mat4 model = mat4(iModel0, iModel1, iModel2, iModel3);
  vec4 local = vec4(aPosition, 1.0);
  vec3 localNormal = aNormal;
  if (uSkinEnabled == 1) {
    mat4 skin = aWeights.x * uBones[int(aJoints.x)] + aWeights.y * uBones[int(aJoints.y)]
              + aWeights.z * uBones[int(aJoints.z)] + aWeights.w * uBones[int(aJoints.w)];
    local = skin * local;
    localNormal = mat3(skin) * localNormal;
  }
  vec4 p = model * local;
  vWorld = p.xyz;
  vNormal = normalize(mat3(iNormal0, iNormal1, iNormal2) * localNormal);
  vColor = aColor * iTint.rgb;
  vOpacity = iTint.a;
  vUV = aUV;
)GLSL";

constexpr const char* kFragmentHead = R"GLSL(#version 300 es
precision highp float;
precision highp sampler2DShadow;
precision highp sampler2D;
#ifndef KERN_LIGHT_PASS
in vec3 vWorld, vNormal, vColor;
in vec2 vUV;
in float vOpacity;
#endif
uniform vec4 uMaterial;
uniform vec3 uSunDirection, uSunColor, uSkyColor, uGroundColor, uEye, uFogColor;
uniform vec3 uEmissive;
uniform float uFogDensity, uExposure, uAlphaCutoff, uEnvIntensity, uSunShadowBias;
uniform float uFogHeightFalloff, uFogSunScatter;
uniform sampler2D uTexture, uSunVolume;
uniform vec3 uVolumeScale;
uniform int uAoOut;  // bit 0: indirect light for AO, bit 1: specular record, bit 2: deferred display transform
uniform sampler2DShadow uSunShadowMap;
uniform mat4 uSunShadowProjection;
uniform int uSunShadowFilter;    // 1, 4 or 9 taps
uniform vec3 uSunShadowTexel;    // map size, 1 / size, one texel in metres
uniform float uSunShadowFade;    // view depth where the shadow fit ends
uniform int uSunShadowEnabled, uHasTexture, uUnlit, uLinearColor, uGrade, uPointLightCount;
uniform vec2 uPbr;
uniform vec4 uPointPosRange[16], uPointColorIntensity[16];
uniform vec3 uPointOrigin, uPointScale;
uniform vec4 uPointRanges[16];
#ifdef KERN_LIGHT_PASS
layout(location=0) out vec4 outHdr;
#else
layout(location=0) out vec4 outColor;
layout(location=1) out vec4 outHdr;
// Ambient occlusion record (scene target only): share of indirect light per channel x (1 - fog), albedo luminance.
layout(location=2) out vec4 outAo;
#endif
)GLSL";

constexpr const char* kFragmentFunctions = R"GLSL(
vec3 encodeNormal(vec3 n) {
  vec2 oct = n.xy / max(dot(abs(n), vec3(1.0)), 1e-8);
  if (n.z < 0.0) oct = (1.0 - abs(oct.yx)) * mix(vec2(-1.0), vec2(1.0), step(vec2(0.0), oct));
  vec2 q = floor(clamp(oct * 0.5 + 0.5, 0.0, 1.0) * 4095.0 + 0.5);
  return vec3(floor(q / 16.0), dot(mod(q, 16.0), vec2(1.0, 16.0))) / 255.0;
}
vec3 envIrradiance(vec3 n) { return environmentIrradiance(n.z); }
vec3 skyReflection(vec3 r, float sharpness) { return environmentReflection(r.z, sharpness); }
const float kInvPi = 0.31830988618;
vec3 kernUnit(vec3 v) { return v * inversesqrt(max(dot(v, v), 1e-12)); }

// Karis' analytic split-sum approximation for mobile. Account for energy
// returned after multiple microfacet bounces (Fdez-Aguera, 2019). No LUT.
vec4 kernEnvironmentBRDF(vec3 conductor, float metal, float rough, float nv) {
  vec4 r = vec4(1.0, 0.0425, 1.04, -0.04) + rough * vec4(-1.0, -0.0275, -0.572, 0.022);
  float a = min(r.x * r.x, exp2(-9.28 * nv)) * r.x + r.y;
  vec2 ab = max(r.zw + vec2(-1.04, 1.04) * a, vec2(0.0));
  float lost = clamp(1.0 - ab.x - ab.y, 0.0, 0.999);
  // Most surfaces (skin, walls, vegetation) need just the dielectric term.
  float dielectric = min(1.0, (0.04 * ab.x + ab.y) / (1.0 - lost * (0.04 + 0.96 / 21.0)));
  if (metal == 0.0) return vec4(dielectric);
  vec3 meanF = conductor + (1.0 - conductor) * (1.0 / 21.0);
  vec3 spec = min(vec3(1.0), (conductor * ab.x + ab.y) / (1.0 - lost * meanF));
  return vec4(mix(vec3(dielectric), spec, metal), dielectric);
}

// Lambert + correlated Smith GGX, shared by sun and finite lights. Compute
// the half-vector terms from dot products. The highlight cap is Kern's
// finite-emitter approximation for very smooth surfaces.
vec3 kernDirect(vec3 n, vec3 v, vec3 l, float nv, float nl, float a, vec3 diffuse, vec3 f0) {
  float vl = clamp(dot(v, l), -1.0, 1.0);
  float invH = inversesqrt(max(2.0 + 2.0 * vl, 1e-6));
  float nh = clamp((dot(n, v) + nl) * invH, 0.0, 1.0);
  float f = 1.0 - clamp((1.0 + vl) * invH, 0.0, 1.0);
  float f5 = f * f * f * f * f;
  vec3 F = f0 + (1.0 - f0) * f5;
  float a2 = a * a;
  float d = (nh * a2 - nh) * nh + 1.0;
  float D = a2 * kInvPi / max(d * d, 1e-12);
  float vis = 0.5 / max(mix(2.0 * nl * nv, nl + nv, a), 1e-4);
  return nl * (0.96 * (1.0 - f5) * diffuse * kInvPi + F * min(D * vis, 10.0));
}
)GLSL";

constexpr const char* kFragmentShadow = R"GLSL(
// Castano's optimised PCF (2013, "The Witness"; as in MJP's shadow sample): a tent-filtered 3x3 (4 taps)
// or 5x5 (9 taps) kernel from bilinear-weighted hardware comparison taps.
// Receiver-plane depth bias (Isidoro 2006): every tap compares against the depth the receiver's own plane has
// at that tap, so a wide kernel on a grazing surface (long sun shadows) does not shadow itself in stripes.
vec2 gShadowUV, gShadowGrad;
float shadowTap(vec2 base, vec2 o, float z) {
  vec2 at = base + o * uSunShadowTexel.y;
  return texture(uSunShadowMap, vec3(at, z + dot(gShadowGrad, at - gShadowUV)));
}
float sunShadow(vec3 uvz) {
  float z = uvz.z - uSunShadowBias;
  if (uSunShadowFilter < 4) return texture(uSunShadowMap, vec3(uvz.xy, z + 0.5 * dot(gShadowGrad, vec2(uSunShadowTexel.y))));
  vec2 uv = uvz.xy * uSunShadowTexel.x;
  vec2 b = floor(uv + 0.5);
  float s = uv.x + 0.5 - b.x, t = uv.y + 0.5 - b.y;
  b = (b - 0.5) * uSunShadowTexel.y;
  if (uSunShadowFilter < 9) {
    float uw0 = 3.0 - 2.0 * s, uw1 = 1.0 + 2.0 * s, u0 = (2.0 - s) / uw0 - 1.0, u1 = s / uw1 + 1.0;
    float vw0 = 3.0 - 2.0 * t, vw1 = 1.0 + 2.0 * t, v0 = (2.0 - t) / vw0 - 1.0, v1 = t / vw1 + 1.0;
    float sum = uw0 * vw0 * shadowTap(b, vec2(u0, v0), z) + uw1 * vw0 * shadowTap(b, vec2(u1, v0), z)
              + uw0 * vw1 * shadowTap(b, vec2(u0, v1), z) + uw1 * vw1 * shadowTap(b, vec2(u1, v1), z);
    return sum / 16.0;
  }
  float uw0 = 4.0 - 3.0 * s, uw1 = 7.0, uw2 = 1.0 + 3.0 * s;
  float u0 = (3.0 - 2.0 * s) / uw0 - 2.0, u1 = (3.0 + s) / uw1, u2 = s / uw2 + 2.0;
  float vw0 = 4.0 - 3.0 * t, vw1 = 7.0, vw2 = 1.0 + 3.0 * t;
  float v0 = (3.0 - 2.0 * t) / vw0 - 2.0, v1 = (3.0 + t) / vw1, v2 = t / vw2 + 2.0;
  float sum = uw0 * vw0 * shadowTap(b, vec2(u0, v0), z) + uw1 * vw0 * shadowTap(b, vec2(u1, v0), z) + uw2 * vw0 * shadowTap(b, vec2(u2, v0), z)
            + uw0 * vw1 * shadowTap(b, vec2(u0, v1), z) + uw1 * vw1 * shadowTap(b, vec2(u1, v1), z) + uw2 * vw1 * shadowTap(b, vec2(u2, v1), z)
            + uw0 * vw2 * shadowTap(b, vec2(u0, v2), z) + uw1 * vw2 * shadowTap(b, vec2(u1, v2), z) + uw2 * vw2 * shadowTap(b, vec2(u2, v2), z);
  return sum / 144.0;
}
)GLSL";

constexpr const char* kFragmentMainHead = R"GLSL(
void main() {
  vec4 texel = uHasTexture == 1 ? texture(uTexture, vUV) : vec4(1.0);
  float alpha = clamp(vOpacity * uMaterial.a * texel.a, 0.0, 1.0);
  // Sample the normal footprint before cutouts or extension discards.
  // Filter the microfacet lobe in slope space to suppress subpixel sparkles.
  vec3 geomNormal = kernUnit(vNormal);
  float normalVariance = 0.0;
  if (uUnlit != 1 && uPbr.x < 1.0) {
    vec3 nx = dFdx(geomNormal), ny = dFdy(geomNormal);
    normalVariance = min(0.18, 0.25 * (dot(nx, nx) + dot(ny, ny)));
  }
  if (alpha < uAlphaCutoff) discard;
)GLSL";

constexpr const char* kFragmentBase = R"GLSL(
  vec3 rawBase = max(vec3(0.0), vColor * uMaterial.rgb * texel.rgb);
  vec3 base = linearInput ? rawBase : srgbToLinear(rawBase);
  vec3 n = geomNormal, sun = kernUnit(uSunDirection);
  float surfaceGlass = 0.0;
  // Surface extensions can vary the GGX lobe without altering the material or its ABI.
  float surfaceRoughness = uPbr.x;
  vec3 emissive = uEmissive;
)GLSL";

// Both paths evaluate exactly the same material hooks before lighting.
// Under pressure, store material parameters in the three existing scene
// attachments. Emission stays HDR, roughness includes the normal footprint.
constexpr const char* kSurfaceRecord = R"GLSL(
#ifdef KERN_GEOMETRY_PASS
  float a = clamp(surfaceRoughness, 0.045, 1.0);
  float rough = sqrt(sqrt(min(1.0, a*a*a*a + normalVariance)));
  // Preserve above-white unlit colours in the floating-point emission target.
  outColor = vec4(sqrt(clamp(base, 0.0, 1.0)), uPbr.y);
  outHdr = uUnlit == 1 ? vec4(emissive + base, -1.0) : vec4(emissive, rough);
  outAo = vec4(encodeNormal(n), surfaceGlass);
}
#else
)GLSL";

constexpr const char* kLightingInput = R"GLSL(
uniform sampler2D uBase, uEmission, uNormal;
uniform bool uDirectDisplay;
uniform mat4 uView;
void main() {
  ivec2 px = ivec2(gl_FragCoord.xy);
  vec4 emission = texelFetch(uEmission, px, 0);
  float d = texelFetch(tDepth, px, 0).r;
  if (d >= 1.0) {
    outHdr = uDirectDisplay ? texelFetch(uBase, px, 0) : emission;
    return;
  }
  vec2 ndc = gl_FragCoord.xy * (2.0 / vec2(textureSize(tDepth, 0))) - 1.0;
  float depth = uProj.w / (2.0 * d - 1.0 + uProj.z);
  vec3 vWorld = uEye + transpose(mat3(uView)) * (vec3(ndc / uProj.xy, -1.0) * depth);
  vec4 albedo = texelFetch(uBase, px, 0), normal = texelFetch(uNormal, px, 0);
  vec3 base = emission.a < 0.0 ? vec3(0.0) : albedo.rgb * albedo.rgb;
  vec3 n = decodeNormal(normal.rgb);
  vec3 sun = kernUnit(uSunDirection), emissive = emission.rgb;
  float surfaceGlass = normal.a, surfaceRoughness = emission.a;
  float alpha = 1.0, normalVariance = 0.0;
  bool unlit = emission.a < 0.0;
  float metalness = albedo.a;
)GLSL";

constexpr const char* kFragmentLighting = R"GLSL(
#ifndef KERN_LIGHT_PASS
  bool unlit = uUnlit == 1;
  float metalness = uPbr.y;
#endif
  vec3 indirect = vec3(0.0), rgb = base;
  float reflection = 0.0, lobe = 0.0, diffuseResponse = 0.0;
  if (!unlit) {
    vec3 V = kernUnit(uEye - vWorld);
    float nv = clamp(dot(n, V), 0.0, 1.0);
    float ndl = clamp(dot(n, sun), 0.0, 1.0);
    float metal = clamp(metalness, 0.0, 1.0);
    float rough = clamp(surfaceRoughness, 0.045, 1.0);
    float a = rough * rough;
    a = sqrt(min(1.0, a * a + normalVariance));
    rough = sqrt(a);
    vec3 conductor = min(base, vec3(1.0));
    vec3 f0 = mix(vec3(0.04), conductor, metal);
    vec3 diffuse = base * (1.0 - metal);
    vec3 hemis = mix(uGroundColor, uSkyColor, clamp(n.z * 0.5 + 0.5, 0.0, 1.0));
    vec3 R = reflect(-V, n);
    vec3 irradiance = envIrradiance(n);
    vec3 specEnv = mix(skyReflection(R, 1.0), irradiance, rough);
    // Mix the two complete lobes. Applying metallic Fresnel to the
    // dielectric diffuse a second time darkens partially metallic surfaces.
    vec4 splitF = kernEnvironmentBRDF(conductor, metal, rough, nv);
    diffuseResponse = dot(diffuse, vec3(0.2126, 0.7152, 0.0722)) * (1.0 - splitF.a);
    indirect = (1.0 - splitF.a) * diffuse * (hemis * kInvPi + irradiance * uEnvIntensity)
             + specEnv * splitF.rgb * uEnvIntensity;
    rgb = indirect;
#ifndef KERN_COMPACT_SURFACE
    if ((uAoOut & 2) != 0 && rough < 0.57) {
      reflection = dot(splitF.rgb, vec3(0.2126, 0.7152, 0.0722)) * (1.0 - smoothstep(0.24, 0.57, rough));
      // Depth-derived screen normals are unreliable on small curved features.
      // Fade to the prefiltered environment before a trace becomes unstable.
      reflection *= 1.0 - smoothstep(0.00012, 0.0016, normalVariance);
      lobe = rough / 0.57;
    }
#endif
    float shadow = 1.0;
    // A draw-uniform branch: no invalid projection or derivatives with shadows off.
    if (uSunShadowEnabled == 1) {
      // Normal offset (Holbert 2011): look the shadow up a texel off the surface along its normal,
      // more where the light grazes it - no acne without a large constant bias (no detached shadows).
      vec3 lookup = vWorld + n * (uSunShadowTexel.z * (0.6 + 1.4 * (1.0 - ndl)));
      vec4 clip = uSunShadowProjection * vec4(lookup, 1.0);
      vec3 uvz = clip.xyz / clip.w * 0.5 + 0.5;
      // Depth slope of the receiver in map space (derivatives must run outside the branch below).
      vec3 sdx = dFdx(uvz), sdy = dFdy(uvz);
      float sdet = sdx.x * sdy.y - sdx.y * sdy.x;
      gShadowUV = uvz.xy;
      gShadowGrad = abs(sdet) > 1e-12 ? vec2(sdx.z * sdy.y - sdy.z * sdx.y, sdy.z * sdx.x - sdx.z * sdy.x) / sdet : vec2(0.0);
      float sgl = length(gShadowGrad) * uSunShadowTexel.y;
      if (sgl > 0.004) gShadowGrad *= 0.004 / sgl;
      // The fit ends at a view plane. Radial distance faded the corners early.
#ifdef KERN_LIGHT_PASS
      float viewDepth = depth;
#else
      float viewDepth = 1.0 / gl_FragCoord.w;
#endif
      if (ndl > 0.0 && viewDepth < uSunShadowFade) {
        if (uvz.x > 0.0 && uvz.x < 1.0 && uvz.y > 0.0 && uvz.y < 1.0 && uvz.z > 0.0 && uvz.z < 1.0) {
          shadow = sunShadow(uvz);
          shadow = mix(shadow, 1.0, smoothstep(uSunShadowFade * 0.9, uSunShadowFade, viewDepth));
        }
      }
    }
    if (ndl * shadow > 0.0)
      rgb += uSunColor * shadow * kernDirect(n, V, sun, nv, ndl, a, diffuse, f0);
    int first = 0, last = uPointLightCount;
    if (last >= 6) {
      // The forward pass packs [first, end) as 32 * first + end.
      // An interval may contain extra lights. The exact sphere test below
      // still decides membership, including at the boundary of a slab.
      ivec3 cell = ivec3(clamp((vWorld - uPointOrigin) * uPointScale, 0.0, 15.0));
      ivec3 code = ivec3(uPointRanges[cell.x].x, uPointRanges[cell.y].y, uPointRanges[cell.z].z);
      ivec3 begin = code / 32, end = code - 32 * begin;
      first = max(max(begin.x, begin.y), begin.z);
      last = min(min(end.x, end.y), end.z);
    }
    for (int i = first; i < last; ++i) {
      vec3 delta = uPointPosRange[i].xyz - vWorld;
      float radius = max(0.1, uPointPosRange[i].w);
      float d2 = dot(delta, delta);
      float nl = dot(n, delta);
      if (d2 >= radius * radius || nl <= 0.0) continue;
      float invD = inversesqrt(max(d2, 1e-12));
      float t = d2 / (radius * radius);
      float attenuation = (1.0 - t) * (1.0 - t) / (1.0 + t);
      // Preserve the artist-facing intensity scale for Lambert diffuse.
      vec3 flux = uPointColorIntensity[i].rgb * (uPointColorIntensity[i].a * (0.12 / kInvPi) * attenuation);
      rgb += flux * kernDirect(n, V, delta * invD, nv, min(nl * invD, 1.0), a, diffuse, f0);
    }
  }
  if (surfaceGlass > 0.0) {
    // Glass mirrors the sky (smooth PBR glass plus a Fresnel term), so panes read light, not black.
    vec3 V = kernUnit(uEye - vWorld);
    float fr = 1.0 - min(abs(dot(V, n)), 1.0);
    fr = fr * fr * fr;
    vec3 skyRefl = skyReflection(reflect(-V, n), 0.6) * uEnvIntensity;
    float g = surfaceGlass * (0.45 + 0.4 * fr);
    rgb = mix(rgb, skyRefl, g);
    indirect = mix(indirect, skyRefl, g);
    diffuseResponse *= 1.0 - g;
  }
#ifdef KERN_LIGHT_PASS
  // GTAO is ready before the lighting pass. Apply visibility to indirect
  // light only, without quantising its share or creating another target.
  if ((uAoOut & 1) != 0 && !unlit) {
    vec3 incoming;
    float visibility = aoVisibility(px, incoming);
    rgb -= indirect * (1.0 - aoMultiBounce(visibility, vec3(diffuseResponse)));
  }
#endif
  rgb += emissive;
  // Optical depth along the actual ray. A height medium uses Beer-Lambert
  // attenuation in linear HDR, before the shoulder and before bloom.
  vec3 toFrag = vWorld - uEye;
  float fogDist = length(toFrag);
  float optical = uFogDensity * fogDist;
  float fog;
  if (uFogHeightFalloff > 0.0 && uFogDensity > 0.0) {
    float k = uFogHeightFalloff, z0 = max(uEye.z, 0.0), z1 = max(vWorld.z, 0.0);
    float dz = k * (z1 - z0);
    optical *= abs(dz) > 1e-4 ? (exp(-k * z0) - exp(-k * z1)) / dz : exp(-k * z0);
    fog = 1.0 - exp(-optical);
    float mu = clamp(dot(toFrag, sun) / max(fogDist, 1e-4), -1.0, 1.0);
    float sunPath = 1.0;
#ifndef KERN_COMPACT_SURFACE
    if (uVolumeScale.z > 0.0) {
      float depth = uVolumeScale.z / gl_FragCoord.w;
      float slice = sqrt(min(depth, 1.0)) * 12.0;
      float tile = min(3.0, floor(slice / 3.0));
      vec2 uv = gl_FragCoord.xy * uVolumeScale.xy;
      vec2 border = vec2(2.0, 0.5) / vec2(textureSize(uSunVolume, 0));
      uv = clamp(uv, border, 1.0 - border);
      vec4 blocked = textureLod(uSunVolume, vec2((tile + uv.x) * 0.25, uv.y), 0.0);
      vec4 f = max(vec4(0.0), 1.0 - abs(vec4(slice - tile * 3.0) - vec4(0, 1, 2, 3)));
      // Past the fitted volume the remaining segment is unshadowed.
      float covered = depth > 1.0 ? (1.0 - exp(-optical / depth)) / max(fog, 1e-6) : 1.0;
      sunPath -= dot(blocked, f) * covered;
    }
#endif
    vec3 air = airRadiance(uFogColor, uSunColor, uFogSunScatter, mu, sunPath);
    rgb = mix(rgb, air, fog);
  } else {
    fog = 1.0 - exp(-optical * optical);
  }
  outHdr = vec4(clamp(rgb, 0.0, 65504.0), alpha);
#ifdef KERN_LIGHT_PASS
  if (uDirectDisplay) {
    vec3 display = acesFilmic(max(rgb, 0.0));
    if (uGrade == 1) display = gradeColor(display);
    outHdr = vec4(linearToSrgb(clamp(display, 0.0, 1.0)), 1.0);
  }
#else
  if ((uAoOut & 4) != 0 && gl_FragCoord.z < 1.0) {
    // An opaque HDR frame needs no intermediate display colour. Use RGB8
    // for the actual shading normal (octahedral, 12 bits per axis).
    outColor = vec4(0.0, 0.0, 0.0, alpha);
#ifndef KERN_COMPACT_SURFACE
    if (reflection > 0.0) {
      outColor.rgb = encodeNormal(n);
    }
#endif
  } else {
    rgb = acesFilmic(rgb);
    if (uGrade == 1) rgb = gradeColor(rgb);
    rgb = linearToSrgb(clamp(rgb, 0.0, 1.0));
    if (uFogHeightFalloff <= 0.0 && fog > 0.0) {
      vec3 fogColor = uFogColor;
      if (uFogSunScatter > 0.0 && fogDist > 1e-4) {
        float mu = max(dot(toFrag / fogDist, sun), 0.0);
        fogColor = mix(fogColor, linearToSrgb(acesFilmic(uSunColor * 0.45)), uFogSunScatter * pow(mu, 8.0));
      }
      rgb = mix(rgb, fogColor, fog);
    }
    outColor = vec4(clamp(rgb, 0.0, 1.0), alpha);
  }
  // The opaque HDR target is internal. Ten fractional bits round-trip
  // exactly in RGBA16F. 1.0 is reserved for the sky and non-reflectors.
  // Leave the displayed alpha and all blended draws untouched.
#ifndef KERN_COMPACT_SURFACE
  if ((uAoOut & 2) != 0) {
    float weight = floor(reflection * (1.0 - fog) * 63.0 + 0.5);
    outHdr.a = weight >= 2.0 ? (64.0 * floor(lobe * 15.0 + 0.5) + weight) / 1024.0 : 1.0;
  }
#endif
  if ((uAoOut & 1) != 0) {
    vec3 total = max(outHdr.rgb, vec3(1e-4));
    outAo = vec4(clamp((1.0 - fog) * indirect / total, 0.0, 1.0), diffuseResponse * (1.0 - fog));
  } else {
    outAo = vec4(0.0, 0.0, 0.0, alpha);  // not in the AO depth (transparent, first person): unoccluded
  }
#endif
}
)GLSL";

}  // namespace

ShaderSource build_standard_shader(Span<ShaderExtension* const> extensions) {
  ShaderSource s;
  s.vertex.reserve(6000);
  s.fragment.reserve(16000);

  s.vertex += kVertexHead;
  for (ShaderExtension* e : extensions) {
    const Span<const ExtensionAttribute> attrs = e->attributes();
    for (std::size_t i = 0; i < attrs.size; ++i) {
      char line[160];
      const u32 size = attrs[i].size;
      std::snprintf(line, sizeof line, "layout(location=%u) in %s %s;\n", e->attribute_base + static_cast<u32>(i),
                    size == 1 ? "float" : size == 2 ? "vec2" : size == 3 ? "vec3" : "vec4", attrs[i].glsl);
      s.vertex += line;
    }
  }
  s.vertex += kVertexUniforms;
  append_hook(s.vertex, extensions, &ShaderExtension::vertex_declarations);
  s.vertex += kVertexMainHead;
  append_hook(s.vertex, extensions, &ShaderExtension::vertex);
  s.vertex += "  gl_Position = uViewProjection * p;\n}\n";

  s.fragment += kFragmentHead;
  s.fragment += kGlslToneMap;
  s.fragment += detail::kEnvironment;
  s.fragment += detail::kAtmosphere;
  s.fragment += kFragmentFunctions;
  s.fragment += kFragmentShadow;
  append_hook(s.fragment, extensions, &ShaderExtension::fragment_declarations);
  s.fragment += kFragmentMainHead;
  append_hook(s.fragment, extensions, &ShaderExtension::fragment_discard);
  s.fragment += "  bool linearInput = uLinearColor == 1;\n";
  append_hook(s.fragment, extensions, &ShaderExtension::fragment_input);
  s.fragment += kFragmentBase;
  append_hook(s.fragment, extensions, &ShaderExtension::fragment_surface);
  s.fragment += kSurfaceRecord;
  s.fragment += kFragmentLighting;
  s.fragment += "#endif\n";
  return s;
}

namespace detail {
ShaderSource deferred_lighting_shader() {
  ShaderSource s;
  s.vertex = R"GLSL(#version 300 es
void main() {
  vec2 uv = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
  gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL";
  s.fragment = kFragmentHead;
  s.fragment.insert(s.fragment.find('\n') + 1, "#define KERN_LIGHT_PASS\n#define KERN_COMPACT_SURFACE\n");
  s.fragment += kGlslToneMap;
  s.fragment += kEnvironment;
  s.fragment += kAtmosphere;
  s.fragment += kFragmentFunctions;
  s.fragment += kFragmentShadow;
  s.fragment += kOcclusion;
  s.fragment += kLightingInput;
  s.fragment += kFragmentLighting;
  return s;
}
}  // namespace detail
}  // namespace kern
