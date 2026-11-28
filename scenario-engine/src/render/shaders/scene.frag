#version 450

// Procedural materials: there are no texture assets, so surface detail (asphalt grain, grass and
// rock variation, window grids, water ripples) is generated from world position in the shader.

layout(set = 0, binding = 0) uniform Frame {
    mat4 viewProj;
    mat4 lightViewProj;
    vec4 camPos;
    vec4 sunDir;
    vec4 sunColor;
    vec4 skyAmbient;
    vec4 groundAmbient;
    vec4 fogColor;
    vec4 params;
    vec4 look;
} f;

layout(set = 0, binding = 1) uniform sampler2DShadow shadowMap;

layout(push_constant) uniform Push {
    mat4 model;
    vec4 tint;
    vec4 extra;
} pc;

layout(location = 0) in vec3 vWorld;
layout(location = 1) in vec3 vNormal;
layout(location = 2) in vec4 vColor;
layout(location = 3) in vec4 vLight;

layout(location = 0) out vec4 outColor;

const int M_GENERIC = 0, M_TERRAIN = 1, M_ROAD = 2, M_MARKING = 3, M_BUILDING = 4, M_FOLIAGE = 5,
          M_CONCRETE = 6, M_SKY = 7, M_WATER = 8, M_PAINT = 9, M_GLASS = 10;

// ------------------------------------------------------------------ noise
float hash(vec3 p) {
    p = fract(p * 0.3183099 + vec3(0.71, 0.113, 0.419));
    p *= 17.0;
    return fract(p.x * p.y * p.z * (p.x + p.y + p.z));
}
float noise(vec3 x) {
    vec3 i = floor(x), fr = fract(x);
    fr = fr * fr * (3.0 - 2.0 * fr);
    return mix(mix(mix(hash(i), hash(i + vec3(1, 0, 0)), fr.x), mix(hash(i + vec3(0, 1, 0)), hash(i + vec3(1, 1, 0)), fr.x), fr.y),
               mix(mix(hash(i + vec3(0, 0, 1)), hash(i + vec3(1, 0, 1)), fr.x), mix(hash(i + vec3(0, 1, 1)), hash(i + vec3(1, 1, 1)), fr.x), fr.y),
               fr.z);
}
float fbm(vec3 p) {
    float s = 0.0, a = 0.5;
    for (int i = 0; i < 4; ++i) { s += a * noise(p); p *= 2.03; a *= 0.5; }
    return s;
}
float hash2(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }

// ------------------------------------------------------------------ lighting helpers
float shadowFactor(vec3 n, vec3 l) {
    if (f.params.z < 0.5) return 1.0;
    vec3 c = vLight.xyz / vLight.w;
    vec2 uv = c.xy * 0.5 + 0.5;
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0 || c.z > 1.0) return 1.0;
    float bias = 0.0006 + 0.0012 * (1.0 - max(dot(n, l), 0.0));
    vec2 texel = 1.0 / vec2(textureSize(shadowMap, 0));
    float s = 0.0;
    // 4x4 PCF with hardware comparison (bilinear per tap): soft edges.
    for (int y = -1; y <= 2; ++y)
        for (int x = -1; x <= 2; ++x)
            s += texture(shadowMap, vec3(uv + (vec2(x, y) - 0.5) * texel * 1.4, c.z - bias));
    return s / 16.0;
}

vec3 skyColor(vec3 dir) {
    vec3 l = normalize(f.sunDir.xyz);
    float up = clamp(dir.z, -0.2, 1.0);
    vec3 zenith = mix(vec3(0.16, 0.36, 0.72), vec3(0.42, 0.47, 0.54), f.look.x);
    zenith = mix(zenith, vec3(0.005, 0.01, 0.03), f.look.y);
    vec3 horizon = f.fogColor.rgb;
    vec3 col = mix(horizon, zenith, pow(max(up, 0.0), 0.55));
    if (up < 0.0) col = mix(horizon, horizon * 0.7, min(1.0, -up * 4.0));
    float sd = max(dot(dir, l), 0.0);
    // Sun glow and disc (hidden under overcast).
    col += f.sunColor.rgb * (0.25 * pow(sd, 8.0) + 0.6 * pow(sd, 64.0)) * (1.0 - 0.8 * f.look.x);
    col += f.sunColor.rgb * smoothstep(0.9994, 0.9998, sd) * 4.0 * (1.0 - f.look.x);
    // Clouds: fbm on a plane projected onto the sky.
    if (up > 0.02) {
        vec2 uv = dir.xy / (up + 0.15) * 1.4 + vec2(f.params.w * 0.004, 0.0);
        float c = fbm(vec3(uv, 0.0) * 2.0);
        float cover = mix(0.58, 0.25, f.look.x);
        float cloud = smoothstep(cover, cover + 0.25, c) * smoothstep(0.02, 0.25, up);
        vec3 cloudCol = mix(vec3(1.0), vec3(0.62, 0.65, 0.7), f.look.x) * (f.skyAmbient.rgb * 0.6 + f.sunColor.rgb * 0.25);
        cloudCol *= 1.0 - 0.85 * f.look.y;
        col = mix(col, cloudCol, cloud * 0.85);
    }
    // Stars at night.
    if (f.look.y > 0.5 && up > 0.05) {
        float star = step(0.9985, hash2(floor(dir.xy / (up + 0.2) * 400.0)));
        col += vec3(star) * 0.8 * (1.0 - f.look.x);
    }
    return col;
}

vec3 aces(vec3 x) {
    const float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

void main() {
    int mat = int(pc.extra.w + 0.5);
    vec3 viewVec = vWorld - f.camPos.xyz;
    float dist = length(viewVec);
    vec3 v = -viewVec / max(dist, 1e-4);
    vec3 color;

    if (pc.extra.z > 0.5 || mat == M_SKY) {
        color = skyColor(normalize(viewVec));
    } else {
        vec3 albedo = vColor.rgb;
        vec3 n = normalize(vNormal);
        if (!gl_FrontFacing) n = -n;
        vec3 l = normalize(f.sunDir.xyz);
        float spec = pc.extra.x;
        float rough = 60.0;
        vec3 emissive = albedo * pc.extra.y;

        if (mat == M_TERRAIN) {
            float big = fbm(vec3(vWorld.xy * 0.035, 1.0));
            float mid = fbm(vec3(vWorld.xy * 0.22, 3.0));
            float fine = noise(vec3(vWorld.xy * 1.7, 5.0));
            albedo *= 0.72 + 0.42 * big + 0.16 * mid + 0.08 * fine;
            // Rock strata on steep ground.
            float steep = smoothstep(0.75, 0.45, n.z);
            float strata = 0.85 + 0.25 * noise(vec3(vWorld.xy * 0.05, vWorld.z * 0.6));
            albedo = mix(albedo, vec3(0.30, 0.29, 0.28) * strata, steep * 0.6);
            // Small-scale bump from noise gradient.
            float e = 0.4;
            float h0 = fbm(vec3(vWorld.xy * 0.5, 7.0));
            float hx = fbm(vec3((vWorld.xy + vec2(e, 0.0)) * 0.5, 7.0));
            float hy = fbm(vec3((vWorld.xy + vec2(0.0, e)) * 0.5, 7.0));
            n = normalize(n + vec3(h0 - hx, h0 - hy, 0.0) * 1.6);
            if (f.look.w > 0.5) { albedo = mix(albedo, vec3(0.86, 0.89, 0.93), smoothstep(0.35, 0.7, n.z) * 0.85); spec = 0.25; rough = 20.0; }
        } else if (mat == M_ROAD) {
            float grain = noise(vec3(vWorld.xy * 6.0, 1.0)) * 0.6 + noise(vec3(vWorld.xy * 23.0, 2.0)) * 0.4;
            float repair = smoothstep(0.55, 0.75, fbm(vec3(vWorld.xy * 0.08, 4.0)));
            albedo *= 0.82 + 0.3 * grain;
            albedo = mix(albedo, albedo * 0.72, repair * 0.6);      // sealed cracks / patches
            float puddle = smoothstep(0.5, 0.7, fbm(vec3(vWorld.xy * 0.15, 9.0))) * f.look.z;
            spec = mix(spec * 0.4, spec * 1.6, puddle);
            rough = mix(30.0, 180.0, puddle);
        } else if (mat == M_MARKING) {
            albedo *= 0.8 + 0.25 * noise(vec3(vWorld.xy * 9.0, 3.0));  // worn paint
        } else if (mat == M_BUILDING) {
            if (abs(n.z) < 0.5) {
                vec2 t = normalize(vec2(-n.y, n.x));
                float u = dot(vWorld.xy, t);
                vec2 cell = vec2(u / 3.2, vWorld.z / 3.6);
                vec2 g = fract(cell);
                float win = step(0.18, g.x) * step(g.x, 0.82) * step(0.28, g.y) * step(g.y, 0.86);
                float id = hash2(floor(cell) + floor(vWorld.xy * 0.01));
                vec3 glass = vec3(0.10, 0.14, 0.18) + 0.08 * id;
                // Windows reflect the sky (Fresnel) and some are lit at night.
                vec3 r = reflect(-v, n);
                float fres = 0.08 + 0.6 * pow(1.0 - max(dot(n, v), 0.0), 5.0);
                vec3 windowCol = mix(glass, skyColor(r) * 0.8, fres);
                if (win > 0.5) {
                    albedo = windowCol;
                    spec = 1.2; rough = 200.0;
                    emissive += vec3(1.0, 0.78, 0.45) * step(0.62, id) * f.look.y * 0.9;
                } else {
                    albedo *= 0.88 + 0.2 * noise(vec3(vWorld * 0.8));
                }
            } else {
                albedo *= 0.75 + 0.3 * noise(vec3(vWorld.xy * 2.0, 0.0));   // roof gravel
            }
        } else if (mat == M_FOLIAGE) {
            albedo *= 0.7 + 0.5 * noise(vec3(vWorld * 1.3));
            n = normalize(n + (vec3(noise(vWorld * 2.1), noise(vWorld * 2.3 + 5.0), noise(vWorld * 1.9 + 9.0)) - 0.5) * 0.9);
        } else if (mat == M_CONCRETE) {
            albedo *= 0.82 + 0.22 * fbm(vec3(vWorld * 0.9)) - 0.1 * smoothstep(0.6, 0.9, fbm(vec3(vWorld.xy * 0.3, vWorld.z * 1.5)));
        } else if (mat == M_WATER) {
            vec3 wn = normalize(vec3((noise(vec3(vWorld.xy * 0.6, f.params.w * 0.4)) - 0.5) * 0.25,
                                     (noise(vec3(vWorld.xy * 0.6 + 7.0, f.params.w * 0.4)) - 0.5) * 0.25, 1.0));
            vec3 r = reflect(-v, wn);
            float fres = 0.04 + 0.96 * pow(1.0 - max(dot(wn, v), 0.0), 5.0);
            albedo = mix(vec3(0.04, 0.09, 0.11), skyColor(r), fres);
            n = wn; spec = 1.5; rough = 300.0;
        } else if (mat == M_PAINT) {
            rough = 90.0;
        }

        float sh = shadowFactor(n, l);
        float diffuse = max(dot(n, l), 0.0) * sh;
        // Hemispherical ambient with a cheap occlusion term (darker toward the ground).
        float ao = 0.55 + 0.45 * clamp(n.z * 0.5 + 0.5, 0.0, 1.0);
        vec3 hemi = mix(f.groundAmbient.rgb, f.skyAmbient.rgb, n.z * 0.5 + 0.5) * ao;
        vec3 h = normalize(l + v);
        float fresnel = 0.04 + 0.96 * pow(1.0 - max(dot(h, v), 0.0), 5.0);
        float specTerm = spec * fresnel * pow(max(dot(n, h), 0.0), rough) * (rough + 8.0) / 48.0 * sh;
        color = albedo * (f.sunColor.rgb * diffuse + hemi) + f.sunColor.rgb * specTerm + emissive;

        // Aerial perspective: exponential-squared fog, brighter toward the sun.
        float fog = 1.0 - exp(-pow(dist * f.params.x, 2.0));
        float sunward = pow(max(dot(-v, l), 0.0), 6.0);
        vec3 fogCol = f.fogColor.rgb + f.sunColor.rgb * sunward * 0.18 * (1.0 - f.look.x);
        color = mix(color, fogCol, clamp(fog, 0.0, 1.0));
    }

    color = aces(color * f.params.y);
    outColor = vec4(pow(color, vec3(1.0 / 2.2)), vColor.a);
}
