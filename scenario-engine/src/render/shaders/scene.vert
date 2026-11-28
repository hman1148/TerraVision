#version 450

layout(set = 0, binding = 0) uniform Frame {
    mat4 viewProj;
    mat4 lightViewProj;
    vec4 camPos;
    vec4 sunDir;        // xyz: direction toward the sun
    vec4 sunColor;
    vec4 skyAmbient;
    vec4 groundAmbient;
    vec4 fogColor;
    vec4 params;        // x: fog density, y: exposure, z: shadows on, w: time (s)
    vec4 look;          // x: overcast 0..1, y: night 0..1, z: wetness 0..1, w: snow 0..1
} f;

layout(push_constant) uniform Push {
    mat4 model;
    vec4 tint;          // rgb multiplier, a: alpha multiplier
    vec4 extra;         // x: specular, y: emissive, z: flags (1 = sky), w: material id
} pc;

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec4 inColor;   // UNORM8, sRGB-encoded

layout(location = 0) out vec3 vWorld;
layout(location = 1) out vec3 vNormal;
layout(location = 2) out vec4 vColor;
layout(location = 3) out vec4 vLight;

void main() {
    vec4 world = pc.model * vec4(inPos, 1.0);
    vWorld = world.xyz;
    vNormal = mat3(pc.model) * inNormal;
    vColor = vec4(pow(inColor.rgb, vec3(2.2)) * pc.tint.rgb, inColor.a * pc.tint.a);
    vLight = f.lightViewProj * world;
    // The shadow pass binds the light matrix as viewProj, so this one shader serves both passes.
    gl_Position = f.viewProj * world;
}
