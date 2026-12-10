#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#include <glad/glad.h>
#include <GLFW/glfw3.h>
#include <iostream>
#include <cmath>
#include <vector>
#include <string>
#include <assimp/Importer.hpp>
#include <assimp/scene.h>
#include <assimp/postprocess.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <unordered_map>
#include <limits>

// ==================== ORBIT CAMERA STATE ====================
int g_scrWidth = 1280;
int g_scrHeight = 720;

float camYaw = 90.0f;   // Horizontal angle (degrees)
float camPitch = 20.0f; // Vertical angle (degrees)
float camRadius = 5.4f; // Distance from car center
glm::vec3 camTarget(0.0f, 0.0f, 0.0f);

bool isDragging = false;
double lastMouseX = 0.0, lastMouseY = 0.0;
bool autoRotate = true;
float carAngle = 0.0f;

void framebuffer_size_callback(GLFWwindow *window, int width, int height)
{
    g_scrWidth = width;
    g_scrHeight = height;
    glViewport(0, 0, width, height);
}

void mouse_button_callback(GLFWwindow *window, int button, int action, int mods)
{
    if (button == GLFW_MOUSE_BUTTON_LEFT)
    {
        if (action == GLFW_PRESS)
        {
            isDragging = true;
            glfwGetCursorPos(window, &lastMouseX, &lastMouseY);
        }
        else if (action == GLFW_RELEASE)
        {
            isDragging = false;
        }
    }
}

void cursor_pos_callback(GLFWwindow *window, double xpos, double ypos)
{
    if (!isDragging)
        return;

    float dx = static_cast<float>(xpos - lastMouseX);
    float dy = static_cast<float>(ypos - lastMouseY);
    lastMouseX = xpos;
    lastMouseY = ypos;

    const float sensitivity = 0.3f;
    camYaw += dx * sensitivity;
    camPitch = std::clamp(camPitch + dy * sensitivity, 3.0f, 85.0f);
}

void scroll_callback(GLFWwindow *window, double xoffset, double yoffset)
{
    camRadius = std::clamp(camRadius - static_cast<float>(yoffset) * 0.45f, 1.5f, 20.0f);
}

int g_paintPreset = 0; // 0=default, 1=red, 2=blue, 3=green, 4=yellow, 5=silver
void key_callback(GLFWwindow *window, int key, int scancode, int action, int mods)
{
    if (action != GLFW_PRESS)
        return;

    if (key == GLFW_KEY_ESCAPE)
        glfwSetWindowShouldClose(window, true);
    else if (key == GLFW_KEY_SPACE)
        autoRotate = !autoRotate;
    else if (key == GLFW_KEY_R)
    {
        camYaw = 90.0f;
        camPitch = 20.0f;
        camRadius = 5.4f;
        carAngle = 0.0f;
    }
    else if (key >= GLFW_KEY_1 && key <= GLFW_KEY_5)
    {
        g_paintPreset = key - GLFW_KEY_1;
    }
}

// ==================== PBR SHADERS ====================
const char *vertexShaderSource = R"(#version 450 core
layout (location = 0) in vec3 aPos;
layout (location = 1) in vec3 aNormal;
layout (location = 2) in vec2 aTexCoords;

out vec3 Normal;
out vec3 WorldPos;
out vec2 TexCoords;

uniform mat4 model;
uniform mat4 view;
uniform mat4 projection;

void main()
{
    WorldPos = vec3(model * vec4(aPos, 1.0));
    Normal = mat3(transpose(inverse(model))) * aNormal;
    TexCoords = aTexCoords;
    gl_Position = projection * view * vec4(WorldPos, 1.0);
}
)";

const char *fragmentShaderSource = R"(#version 450 core
out vec4 FragColor;
in vec2 TexCoords;
uniform sampler2D albedoMap;
uniform int hasAlbedoMap;
in vec3 Normal;
in vec3 WorldPos;

// Base PBR Material Parameters
uniform vec3 albedo;
uniform float metallic;
uniform float roughness;
uniform float ao;
uniform vec3 emissive;

// Automotive Extensions
uniform float clearcoat;
uniform float clearcoatRoughness;
uniform float opacity;
uniform int isGlass;

// IBL Maps
uniform samplerCube irradianceMap;
uniform samplerCube prefilterMap;
uniform sampler2D brdfLUT;

// Direct Light and Camera
uniform vec3 lightPos;
uniform vec3 lightColor;
uniform vec3 camPos;

const float PI = 3.14159265359;

float DistributionGGX(vec3 N, vec3 H, float rough) {
    float a = rough * rough;
    float a2 = a * a;
    float NdotH = max(dot(N, H), 0.0);
    float denom = (NdotH * NdotH * (a2 - 1.0) + 1.0);
    return a2 / (PI * denom * denom + 0.0001);
}

float GeometrySchlickGGX(float NdotV, float rough) {
    float r = (rough + 1.0);
    float k = (r * r) / 8.0;
    return NdotV / (NdotV * (1.0 - k) + k + 0.0001);
}

float GeometrySmith(vec3 N, vec3 V, vec3 L, float rough) {
    return GeometrySchlickGGX(max(dot(N, V), 0.0), rough) *
           GeometrySchlickGGX(max(dot(N, L), 0.0), rough);
}

vec3 FresnelSchlick(float cosTheta, vec3 F0) {
    return F0 + (1.0 - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

vec3 FresnelSchlickRoughness(float cosTheta, vec3 F0, float rough) {
    return F0 + (max(vec3(1.0 - rough), F0) - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

vec3 ACESFilm(vec3 x) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

void main() {
    vec3 N = normalize(Normal);
    // Flip normals on back-facing single-sided glass meshes
    if (isGlass == 1 && !gl_FrontFacing) {
        N = -N;
    }

    vec3 V = normalize(camPos - WorldPos);
    vec3 R = reflect(-V, N);
    float NdotV = max(dot(N, V), 0.001);

    const float MAX_REFLECTION_LOD = 4.0;

    // ==================== GLASS SHADER PATH ====================
    if (isGlass == 1) {
        vec3 F_glass = FresnelSchlick(NdotV, vec3(0.04));

        // Sharp environment reflection + Snell refraction (IOR ~ 1.52)
        vec3 reflectColor = textureLod(prefilterMap, R, 0.0).rgb;
        vec3 T = refract(-V, N, 1.0 / 1.52);
        if (length(T) < 0.001) T = R; // Total internal reflection fallback
        vec3 refractColor = textureLod(prefilterMap, T, 0.25).rgb * albedo;

        // Sharp direct specular glint on windshield
        vec3 L = normalize(lightPos - WorldPos);
        vec3 H = normalize(V + L);
        float dist = length(lightPos - WorldPos);
        vec3 radiance = lightColor / (dist * dist);
        float NdotL = max(dot(N, L), 0.0);
        float D = DistributionGGX(N, H, 0.02);
        float G = GeometrySmith(N, V, L, 0.02);
        vec3 F_dir = FresnelSchlick(max(dot(H, V), 0.0), vec3(0.04));
        vec3 directSpec = ((D * G * F_dir) / (4.0 * NdotV * NdotL + 0.0001)) * radiance * NdotL;

        vec3 color = mix(refractColor, reflectColor, F_glass.r) + directSpec;

        // Tone mapping + gamma
        color = ACESFilm(color);
        color = pow(color, vec3(1.0 / 2.2));

        // More transparent straight-on, mirror-like at grazing angles
        float finalAlpha = clamp(opacity + F_glass.r * (1.0 - opacity), 0.0, 1.0);
        FragColor = vec4(color, finalAlpha);
        return;
    }

    // ==================== OPAQUE + CLEAR COAT PBR PATH ====================
   vec3 baseAlbedo = albedo;
    if (hasAlbedoMap == 1) {
        vec4 texSample = texture(albedoMap, TexCoords);
        if (texSample.a < 0.1) discard; // Cutout support for mesh grilles/decals
        baseAlbedo *= texSample.rgb;
    }
    vec3 F0 = mix(vec3(0.04), baseAlbedo, metallic);
    

    // 1. Direct Point Light (Base Layer + Clear Coat Layer)
    vec3 Lo = vec3(0.0);
    {
        vec3 L = normalize(lightPos - WorldPos);
        vec3 H = normalize(V + L);
        float dist = length(lightPos - WorldPos);
        vec3 radiance = lightColor / (dist * dist);
        float NdotL = max(dot(N, L), 0.0);

        // Base Cook-Torrance BRDF
        float NDF = DistributionGGX(N, H, roughness);
        float G   = GeometrySmith(N, V, L, roughness);
        vec3 F    = FresnelSchlick(max(dot(H, V), 0.0), F0);

        vec3 baseSpec = (NDF * G * F) / (4.0 * NdotV * NdotL + 0.0001);
        vec3 kD = (vec3(1.0) - F) * (1.0 - metallic);
        vec3 baseBRDF = kD * baseAlbedo / PI + baseSpec;

        // Clear Coat Layer (dielectric IOR 1.5 -> F0 = 0.04)
        float Dc = DistributionGGX(N, H, clearcoatRoughness);
        float Gc = GeometrySmith(N, V, L, clearcoatRoughness);
        float Fc = FresnelSchlick(max(dot(H, V), 0.0), vec3(0.04)).r * clearcoat;
        float ccSpec = (Dc * Gc * Fc) / (4.0 * NdotV * NdotL + 0.0001);

        Lo += (baseBRDF * (1.0 - Fc) + vec3(ccSpec)) * radiance * NdotL;
    }

    // 2. Image-Based Lighting (Base Layer)
    vec3 F_ibl = FresnelSchlickRoughness(NdotV, F0, roughness);
    vec3 kD_ibl = (1.0 - F_ibl) * (1.0 - metallic);
    vec3 irradiance = texture(irradianceMap, N).rgb;
    vec3 diffuse = irradiance * baseAlbedo;

    vec3 prefilteredColor = textureLod(prefilterMap, R, roughness * MAX_REFLECTION_LOD).rgb;
    vec2 brdf = texture(brdfLUT, vec2(NdotV, roughness)).rg;
    vec3 baseSpecIBL = prefilteredColor * (F_ibl * brdf.x + brdf.y);
    vec3 baseAmbient = (kD_ibl * diffuse + baseSpecIBL) * ao;

    // 3. Image-Based Lighting (Clear Coat Layer)
    vec3 F_cc_ibl = FresnelSchlickRoughness(NdotV, vec3(0.04), clearcoatRoughness);
    vec3 ccPrefiltered = textureLod(prefilterMap, R, clearcoatRoughness * MAX_REFLECTION_LOD).rgb;
    vec2 ccBrdf = texture(brdfLUT, vec2(NdotV, clearcoatRoughness)).rg;
    vec3 ccSpecIBL = clearcoat * ccPrefiltered * (F_cc_ibl * ccBrdf.x + ccBrdf.y);

    vec3 ambient = baseAmbient * (1.0 - F_cc_ibl * clearcoat) + ccSpecIBL * ao;
    vec3 color = ambient + Lo + emissive;

    // 4. HDR Tone Mapping and Gamma Correction
    color = ACESFilm(color);
    color = pow(color, vec3(1.0 / 2.2));

    FragColor = vec4(color, 1.0);
}
)";

// ==================== IBL & SKYBOX SHADERS ====================
const char *cubemapVertSrc = R"(#version 450 core
layout (location = 0) in vec3 aPos;
out vec3 WorldPos;
uniform mat4 projection;
uniform mat4 view;
void main() {
    WorldPos = aPos;
    gl_Position = projection * view * vec4(WorldPos, 1.0);
}
)";

const char *equirectFragSrc = R"(#version 450 core
out vec4 FragColor;
in vec3 WorldPos;
uniform sampler2D equirectangularMap;
const vec2 invAtan = vec2(0.1591, 0.3183);
vec2 SampleSphericalMap(vec3 v) {
    vec2 uv = vec2(atan(v.z, v.x), asin(v.y));
    uv *= invAtan;
    uv += 0.5;
    return uv;
}
void main() {
    vec2 uv = SampleSphericalMap(normalize(WorldPos));
    FragColor = vec4(texture(equirectangularMap, uv).rgb, 1.0);
}
)";

const char *irradianceFragSrc = R"(#version 450 core
out vec4 FragColor;
in vec3 WorldPos;
uniform samplerCube environmentMap;
const float PI = 3.14159265359;
void main() {
    vec3 N = normalize(WorldPos);
    vec3 irradiance = vec3(0.0);
    vec3 up    = abs(N.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(0.0, 0.0, 1.0);
    vec3 right = normalize(cross(up, N));
    up         = normalize(cross(N, right));

    float sampleDelta = 0.025;
    float nrSamples = 0.0;
    for (float phi = 0.0; phi < 2.0 * PI; phi += sampleDelta) {
        for (float theta = 0.0; theta < 0.5 * PI; theta += sampleDelta) {
            vec3 tangentSample = vec3(sin(theta) * cos(phi), sin(theta) * sin(phi), cos(theta));
            vec3 sampleVec = tangentSample.x * right + tangentSample.y * up + tangentSample.z * N;
            irradiance += texture(environmentMap, sampleVec).rgb * cos(theta) * sin(theta);
            nrSamples++;
        }
    }
    irradiance = PI * irradiance * (1.0 / float(nrSamples));
    FragColor = vec4(irradiance, 1.0);
}
)";

const char *prefilterFragSrc = R"(#version 450 core
out vec4 FragColor;
in vec3 WorldPos;
uniform samplerCube environmentMap;
uniform float roughness;
const float PI = 3.14159265359;

float DistributionGGX(vec3 N, vec3 H, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float NdotH = max(dot(N, H), 0.0);
    float denom = (NdotH * NdotH * (a2 - 1.0) + 1.0);
    return a2 / (PI * denom * denom);
}

float RadicalInverse_VdC(uint bits) {
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return float(bits) * 2.3283064365386963e-10;
}

vec2 Hammersley(uint i, uint N) {
    return vec2(float(i)/float(N), RadicalInverse_VdC(i));
}

vec3 ImportanceSampleGGX(vec2 Xi, vec3 N, float roughness) {
    float a = roughness * roughness;
    float phi = 2.0 * PI * Xi.x;
    float cosTheta = sqrt((1.0 - Xi.y) / (1.0 + (a*a - 1.0) * Xi.y));
    float sinTheta = sqrt(1.0 - cosTheta * cosTheta);
    vec3 H = vec3(cos(phi) * sinTheta, sin(phi) * sinTheta, cosTheta);
    vec3 up = abs(N.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
    vec3 tangent = normalize(cross(up, N));
    vec3 bitangent = cross(N, tangent);
    return normalize(tangent * H.x + bitangent * H.y + N * H.z);
}

void main() {
    vec3 N = normalize(WorldPos);
    vec3 R = N;
    vec3 V = R;
    const uint SAMPLE_COUNT = 1024u;
    vec3 prefilteredColor = vec3(0.0);
    float totalWeight = 0.0;

    for (uint i = 0u; i < SAMPLE_COUNT; ++i) {
        vec2 Xi = Hammersley(i, SAMPLE_COUNT);
        vec3 H = ImportanceSampleGGX(Xi, N, roughness);
        vec3 L = normalize(2.0 * dot(V, H) * H - V);
        float NdotL = max(dot(N, L), 0.0);
        if (NdotL > 0.0) {
            float D = DistributionGGX(N, H, roughness);
            float NdotH = max(dot(N, H), 0.0);
            float HdotV = max(dot(H, V), 0.0);
            float pdf = D * NdotH / (4.0 * HdotV) + 0.0001;
            float resolution = 512.0;
            float saTexel  = 4.0 * PI / (6.0 * resolution * resolution);
            float saSample = 1.0 / (float(SAMPLE_COUNT) * pdf + 0.0001);
            float mipLevel = roughness == 0.0 ? 0.0 : 0.5 * log2(saSample / saTexel);
            prefilteredColor += textureLod(environmentMap, L, mipLevel).rgb * NdotL;
            totalWeight += NdotL;
        }
    }
    FragColor = vec4(prefilteredColor / totalWeight, 1.0);
}
)";

const char *brdfVertSrc = R"(#version 450 core
layout (location = 0) in vec3 aPos;
layout (location = 1) in vec2 aTexCoords;
out vec2 TexCoords;
void main() {
    TexCoords = aTexCoords;
    gl_Position = vec4(aPos, 1.0);
}
)";

const char *brdfFragSrc = R"(#version 450 core
out vec2 FragColor;
in vec2 TexCoords;
const float PI = 3.14159265359;

float RadicalInverse_VdC(uint bits) {
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return float(bits) * 2.3283064365386963e-10;
}
vec2 Hammersley(uint i, uint N) { return vec2(float(i)/float(N), RadicalInverse_VdC(i)); }
vec3 ImportanceSampleGGX(vec2 Xi, vec3 N, float roughness) {
    float a = roughness * roughness;
    float phi = 2.0 * PI * Xi.x;
    float cosTheta = sqrt((1.0 - Xi.y) / (1.0 + (a*a - 1.0) * Xi.y));
    float sinTheta = sqrt(1.0 - cosTheta * cosTheta);
    vec3 H = vec3(cos(phi) * sinTheta, sin(phi) * sinTheta, cosTheta);
    vec3 up = abs(N.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
    vec3 tangent = normalize(cross(up, N));
    vec3 bitangent = cross(N, tangent);
    return normalize(tangent * H.x + bitangent * H.y + N * H.z);
}
float GeometrySchlickGGX(float NdotV, float roughness) {
    float a = roughness;
    float k = (a * a) / 2.0;
    return NdotV / (NdotV * (1.0 - k) + k);
}
float GeometrySmith(vec3 N, vec3 V, vec3 L, float roughness) {
    return GeometrySchlickGGX(max(dot(N, V), 0.0), roughness) *
           GeometrySchlickGGX(max(dot(N, L), 0.0), roughness);
}

void main() {
    float NdotV = TexCoords.x;
    float roughness = TexCoords.y;
    vec3 V = vec3(sqrt(1.0 - NdotV * NdotV), 0.0, NdotV);
    float A = 0.0, B = 0.0;
    vec3 N = vec3(0.0, 0.0, 1.0);
    const uint SAMPLE_COUNT = 1024u;
    for (uint i = 0u; i < SAMPLE_COUNT; ++i) {
        vec2 Xi = Hammersley(i, SAMPLE_COUNT);
        vec3 H = ImportanceSampleGGX(Xi, N, roughness);
        vec3 L = normalize(2.0 * dot(V, H) * H - V);
        float NdotL = max(L.z, 0.0);
        float NdotH = max(H.z, 0.0);
        float VdotH = max(dot(V, H), 0.0);
        if (NdotL > 0.0) {
            float G = GeometrySmith(N, V, L, roughness);
            float G_Vis = (G * VdotH) / (NdotH * NdotV);
            float Fc = pow(1.0 - VdotH, 5.0);
            A += (1.0 - Fc) * G_Vis;
            B += Fc * G_Vis;
        }
    }
    FragColor = vec2(A, B) / float(SAMPLE_COUNT);
}
)";

const char *backgroundVertSrc = R"(#version 450 core
layout (location = 0) in vec3 aPos;
out vec3 WorldPos;
uniform mat4 projection;
uniform mat4 view;
void main() {
    WorldPos = aPos;
    mat4 rotView = mat4(mat3(view));
    vec4 clipPos = projection * rotView * vec4(WorldPos, 1.0);
    gl_Position = clipPos.xyww;
}
)";

const char *backgroundFragSrc = R"(#version 450 core
out vec4 FragColor;
in vec3 WorldPos;
uniform samplerCube environmentMap;

vec3 ACESFilm(vec3 x) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

void main() {
    vec3 envColor = textureLod(environmentMap, WorldPos, 0.0).rgb;
    envColor = ACESFilm(envColor);
    envColor = pow(envColor, vec3(1.0 / 2.2));
    FragColor = vec4(envColor, 1.0);
}
)";

// Depth-only pass for shadow map
const char *shadowDepthVertSrc = R"(#version 450 core
layout (location = 0) in vec3 aPos;
uniform mat4 lightSpaceMatrix;
uniform mat4 model;
void main() {
    gl_Position = lightSpaceMatrix * model * vec4(aPos, 1.0);
}
)";

const char *shadowDepthFragSrc = R"(#version 450 core
void main() {}
)";

// Transparent shadow-catcher ground plane
const char *groundVertSrc = R"(#version 450 core
layout (location = 0) in vec3 aPos;
out vec3 WorldPos;
out vec4 LightSpacePos;
uniform mat4 view;
uniform mat4 projection;
uniform mat4 lightSpaceMatrix;
void main() {
    WorldPos = aPos;
    LightSpacePos = lightSpaceMatrix * vec4(aPos, 1.0);
    gl_Position = projection * view * vec4(aPos, 1.0);
}
)";

const char *groundFragSrc = R"(#version 450 core
out vec4 FragColor;
in vec3 WorldPos;
in vec4 LightSpacePos;

uniform sampler2D shadowMap;
uniform mat4 invCarModel;   // Aligns undercarriage contact AO with the spinning car
uniform vec2 carHalfExtents; // (halfWidth, halfLength)
uniform float groundRadius;

float computePCFShadow(vec4 fragPosLightSpace) {
    vec3 projCoords = fragPosLightSpace.xyz / fragPosLightSpace.w;
    projCoords = projCoords * 0.5 + 0.5;
    if (projCoords.z > 1.0 || projCoords.x < 0.0 || projCoords.x > 1.0 ||
        projCoords.y < 0.0 || projCoords.y > 1.0)
        return 0.0;

    float currentDepth = projCoords.z;
    float bias = 0.0025;
    float shadow = 0.0;
    vec2 texelSize = 1.0 / textureSize(shadowMap, 0);

    // 5x5 soft PCF kernel
    for (int x = -2; x <= 2; ++x) {
        for (int y = -2; y <= 2; ++y) {
            float pcfDepth = texture(shadowMap, projCoords.xy + vec2(x, y) * texelSize).r;
            shadow += (currentDepth - bias) > pcfDepth ? 1.0 : 0.0;
        }
    }
    return shadow / 25.0;
}

void main() {
    // 1. Real cast shadow from the Porsche silhouette
    float castShadow = computePCFShadow(LightSpacePos) * 0.58;

    // 2. Soft undercarriage contact ambient occlusion (tracks car rotation)
    vec3 localPos = (invCarModel * vec4(WorldPos, 1.0)).xyz;
    vec2 normDist = abs(localPos.xz) / (carHalfExtents * 1.08);
    float boxDist = length(max(normDist - vec2(0.55), 0.0));
    float contactAO = (1.0 - smoothstep(0.0, 0.72, boxDist)) * 0.62;

    // 3. Radial fade so the ground quad never shows a visible square border
    float radialFade = 1.0 - smoothstep(groundRadius * 0.45, groundRadius, length(WorldPos.xz));

    float totalShadow = clamp(max(castShadow, contactAO) + castShadow * 0.25, 0.0, 0.85) * radialFade;
    if (totalShadow < 0.003) discard;

    // Deep neutral-cool shadow color blended transparently onto the HDRI floor
    FragColor = vec4(0.015, 0.018, 0.024, totalShadow);
}
)";

struct Material
{
    std::string name;
    glm::vec3 albedo = glm::vec3(0.5f);
    glm::vec3 emissive = glm::vec3(0.0f);
    float metallic = 0.0f;
    float roughness = 0.5f;
    float ao = 1.0f;
    float clearcoat = 0.0f;
    float clearcoatRough = 0.04f;
    float opacity = 1.0f;
    bool isGlass = false;
    bool isPaint = false; // Enables live paint-preset hotkeys
    unsigned int albedoMap = 0;
};

struct ModelBounds
{
    glm::vec3 size = glm::vec3(2.0f, 1.3f, 4.5f);
    float halfWidth = 1.0f;
    float halfLength = 2.25f;
    float height = 1.3f;
    float radius = 2.5f;
};

std::unordered_map<std::string, unsigned int> g_textureCache;

glm::mat4 aiToGlm(const aiMatrix4x4 &m)
{
    return glm::mat4(
        m.a1, m.b1, m.c1, m.d1,
        m.a2, m.b2, m.c2, m.d2,
        m.a3, m.b3, m.c3, m.d3,
        m.a4, m.b4, m.c4, m.d4);
}

unsigned int loadTexture2D(const std::string &rawPath, const std::string &modelDir, bool isSRGB = true)
{
    namespace fs = std::filesystem;
    std::string filename = fs::path(rawPath).filename().string();
    std::string relPath = fs::path(rawPath).relative_path().string();
    std::string pngName = fs::path(filename).replace_extension(".png").string();

    // Try direct path, relative to .obj, local textures/, and sibling ../textures/
    std::vector<fs::path> candidates = {
        fs::path(modelDir) / "texture" / pngName,
        fs::path(modelDir) / "textures" / pngName,
        fs::path(modelDir) / pngName,
        fs::path(rawPath).replace_extension(".png"),
        fs::path(rawPath),
        fs::path(modelDir) / relPath,
        fs::path(modelDir) / filename,
        fs::path(modelDir) / "texture" / filename,
        fs::path(modelDir) / "textures" / filename,
        fs::path(modelDir) / ".." / "textures" / filename};

    fs::path resolved;
    for (const auto &c : candidates)
    {
        std::error_code ec;
        if (fs::exists(c, ec) && fs::is_regular_file(c, ec))
        {
            resolved = fs::weakly_canonical(c, ec);
            break;
        }
    }

    if (resolved.empty())
    {
        std::cout << "  [Texture Missing] " << rawPath << std::endl;
        return 0;
    }

    std::string key = resolved.string();
    if (g_textureCache.count(key))
        return g_textureCache[key];

    stbi_set_flip_vertically_on_load(true);
    int w, h, ch;
    unsigned char *data = stbi_load(key.c_str(), &w, &h, &ch, 4);
    if (!data)
    {
        std::cout << "  [Texture Failed] " << key << std::endl;
        return 0;
    }

    GLenum internalFmt = isSRGB ? GL_SRGB8_ALPHA8 : GL_RGBA8;
    GLenum dataFmt = GL_RGBA;
    

    unsigned int texID;
    glGenTextures(1, &texID);
    glBindTexture(GL_TEXTURE_2D, texID);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, internalFmt, w, h, 0, dataFmt, GL_UNSIGNED_BYTE, data);
    glGenerateMipmap(GL_TEXTURE_2D);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    if (glfwExtensionSupported("GL_EXT_texture_filter_anisotropic"))
    {
        float maxAniso = 1.0f;
        glGetFloatv(0x84FF /* GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT */, &maxAniso);
        glTexParameterf(GL_TEXTURE_2D, 0x84FE /* GL_TEXTURE_MAX_ANISOTROPY_EXT */, std::min(maxAniso, 8.0f));
    }

    stbi_image_free(data);
    g_textureCache[key] = texID;
    std::cout << "  [Texture Loaded] " << filename << " (" << w << "x" << h << ")" << std::endl;
    return texID;
}

struct Mesh
{
    unsigned int VAO = 0;
    unsigned int VBO = 0;
    int vertexCount = 0;
    Material mat;
};

std::string toLower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c)
                   { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool containsAny(const std::string &str, const std::vector<std::string> &keywords)
{
    for (const auto &k : keywords)
        if (str.find(k) != std::string::npos)
            return true;
    return false;
}

// Map exact lowercase .mtl material names -> forced category
// Valid categories: "paint", "glass", "rubber", "rim", "rotor", "caliper", "carbon", "trim", "emissive_red", "emissive_white"
std::unordered_map<std::string, std::string> g_materialOverrides = {
    // Keep interior leather/decals from turning into glossy car paint
    {"int_leather_paint1", "trim"},
    {"int_leather_paint2", "trim"},
    {"int_leather_paint3", "trim"},
    {"int_leather_paint4", "trim"},
    {"int_leather_paint5", "trim"},
    {"int_leather_paint6", "trim"},
    {"int_light_paint1", "emissive_white"},
    {"int_decal_paint", "default"},
    {"ext_decal_paint", "default"},

    // Taillights, third brake light, and glowing cluster needles
    {"ext_tl_third_brake", "emissive_red"},
    {"ext_tl_emissive", "emissive_red"},
    {"ext_emissive_strip", "emissive_red"},
    {"int_cluster_needle_emissive", "emissive_red"},
    {"ext_glass_red", "red_glass"},

    // Gloss black aero/trim, dark satin chrome, and matte Alcantara
    {"ext_plastic_gloss", "gloss_black"},
    {"int_plastic_gloss", "gloss_black"},
    {"int_chrome_black", "dark_chrome"},
    {"ext_rim_plastic", "trim"},
    {"int_carpet", "trim"},
    {"int_fabric", "trim"},
    {"int_speaker", "trim"},
    {"int_stitch", "trim"},
    {"int_stitching_2", "trim"},
    {"ext_defrost", "trim"}};
Material classifyMaterial(aiMaterial *aiMat, const std::string &modelDir, unsigned int numFaces)
{
    Material mat;
    aiString rawName;
    aiMat->Get(AI_MATKEY_NAME, rawName);
    mat.name = rawName.C_Str();
    std::string lower = toLower(mat.name);

    aiColor3D kd(0.5f, 0.5f, 0.5f);
    aiMat->Get(AI_MATKEY_COLOR_DIFFUSE, kd);
    glm::vec3 mtlColor(
        std::pow(std::clamp(kd.r, 0.0f, 1.0f), 2.2f),
        std::pow(std::clamp(kd.g, 0.0f, 1.0f), 2.2f),
        std::pow(std::clamp(kd.b, 0.0f, 1.0f), 2.2f));

    float aiOpacity = 1.0f;
    aiMat->Get(AI_MATKEY_OPACITY, aiOpacity);

    // Check explicit override first, otherwise classify by keywords
    std::string tag;
    if (g_materialOverrides.count(lower))
        tag = g_materialOverrides[lower];
    else if (containsAny(lower, {"taillight", "rearlight", "rear_light", "brake_light", "stoplight"}))
        tag = "emissive_red";
    else if (containsAny(lower, {"drl", "headlight_led", "light_emissive", "bulb"}))
        tag = "emissive_white";
    else if (containsAny(lower, {"glass", "window", "windshield", "lens", "headlight_glass", "transparent"}) || aiOpacity < 0.95f)
        tag = "glass";
    else if (containsAny(lower, {"tire", "tyre", "rubber", "michelin", "pirelli", "tread", "sidewall"}))
        tag = "rubber";
    else if (containsAny(lower, {"caliper", "brembo"}))
        tag = "caliper";
    else if (containsAny(lower, {"disc", "rotor", "brake"}))
        tag = "rotor";
    else if (containsAny(lower, {"rim", "wheel", "alloy", "spoke", "centerlock", "hub"}))
        tag = "rim";
    else if (containsAny(lower, {"chrome", "exhaust", "steel", "alum", "silver", "metal", "badge", "logo"}))
        tag = "chrome";
    else if (containsAny(lower, {"carbon", "diffuser", "splitter", "wing", "spoiler"}))
        tag = "carbon";
    else if (containsAny(lower, {"paint", "body", "carpaint", "chassis", "exterior", "coat", "shell", "livery", "fender", "hood", "door", "bumper"}))
        tag = "paint";
    else if (containsAny(lower, {"interior", "plastic", "trim", "grille", "grill", "seat", "matte", "black", "dash", "vent", "cage", "roll"}))
        tag = "trim";
    else
        tag = "default";

    if (tag == "emissive_red")
    {
        mat.albedo = glm::vec3(0.45f, 0.01f, 0.01f);
        mat.emissive = glm::vec3(3.2f, 0.08f, 0.05f); // HDR red glow before ACES
        mat.metallic = 0.0f;
        mat.roughness = 0.15f;
        mat.clearcoat = 1.0f;
        mat.clearcoatRough = 0.04f;
    }
    else if (tag == "emissive_white")
    {
        mat.albedo = glm::vec3(0.95f, 0.97f, 1.0f);
        mat.emissive = glm::vec3(4.5f, 4.7f, 5.0f);
        mat.metallic = 0.0f;
        mat.roughness = 0.10f;
    }
    else if (tag == "glass")
    {
        mat.albedo = glm::vec3(0.05f, 0.07f, 0.09f);
        mat.metallic = 0.0f;
        mat.roughness = 0.02f;
        mat.opacity = 0.25f;
        mat.isGlass = true;
    }
    else if (tag == "rubber")
    {
        mat.albedo = glm::vec3(0.022f, 0.022f, 0.025f);
        mat.metallic = 0.0f;
        mat.roughness = 0.82f;
    }
    else if (tag == "caliper")
    {
        mat.albedo = glm::vec3(0.85f, 0.58f, 0.02f); // Porsche PCCB yellow
        mat.metallic = 0.15f;
        mat.roughness = 0.25f;
        mat.clearcoat = 0.9f;
        mat.clearcoatRough = 0.06f;
    }
    else if (tag == "rotor")
    {
        mat.albedo = glm::vec3(0.55f, 0.56f, 0.58f);
        mat.metallic = 0.92f;
        mat.roughness = 0.34f; // Brushed iron/steel look
    }
    else if (tag == "rim")
    {
        mat.albedo = glm::vec3(0.28f, 0.29f, 0.32f); // Satin dark alloy
        mat.metallic = 0.90f;
        mat.roughness = 0.24f;
        mat.clearcoat = 0.4f;
        mat.clearcoatRough = 0.08f;
    }
    else if (tag == "chrome")
    {
        mat.albedo = glm::vec3(0.88f, 0.89f, 0.91f);
        mat.metallic = 0.98f;
        mat.roughness = 0.08f;
    }
    else if (tag == "carbon")
    {
        mat.albedo = glm::vec3(0.035f, 0.035f, 0.04f);
        mat.metallic = 0.12f;
        mat.roughness = 0.32f;
        mat.clearcoat = 0.95f;
        mat.clearcoatRough = 0.05f;
    }
    else if (tag == "paint")
    {
        mat.albedo = glm::vec3(0.58f, 0.018f, 0.018f); // Guards Red metallic base
        mat.metallic = 0.52f;                          // Realistic automotive metallic (less mirror-like than 0.80)
        mat.roughness = 0.26f;                         // Flake scatter under the lacquer
        mat.clearcoat = 1.0f;
        mat.clearcoatRough = 0.035f; // Wet-look top coat
        mat.isPaint = true;
    }
    else if (tag == "trim")
    {
        mat.albedo = glm::vec3(0.035f, 0.035f, 0.038f);
        mat.metallic = 0.04f;
        mat.roughness = 0.58f;
    }
    else if (tag == "gloss_black")
    {
        mat.albedo = glm::vec3(0.012f, 0.012f, 0.014f);
        mat.metallic = 0.05f;
        mat.roughness = 0.16f;
        mat.clearcoat = 1.0f;
        mat.clearcoatRough = 0.04f;
    }
    else if (tag == "dark_chrome")
    {
        mat.albedo = glm::vec3(0.08f, 0.08f, 0.09f);
        mat.metallic = 0.92f;
        mat.roughness = 0.22f;
    }
    else if (tag == "red_glass")
    {
        mat.albedo = glm::vec3(0.55f, 0.015f, 0.015f);
        mat.metallic = 0.0f;
        mat.roughness = 0.03f;
        mat.opacity = 0.55f;
        mat.isGlass = true;
    }
    else
    {
        mat.albedo = (glm::length(mtlColor) < 0.01f) ? glm::vec3(0.12f) : mtlColor;
        mat.metallic = 0.15f;
        mat.roughness = 0.42f;
    }

   aiString texPath;
    if (aiMat->GetTexture(aiTextureType_DIFFUSE, 0, &texPath) == AI_SUCCESS ||
        aiMat->GetTexture(aiTextureType_BASE_COLOR, 0, &texPath) == AI_SUCCESS)
    {
        std::string texLower = toLower(texPath.C_Str());
        bool isUtilityTex = containsAny(texLower, {"null.", "_ao.", "metal_detail"});
        if (!isUtilityTex)
        {
            mat.albedoMap = loadTexture2D(texPath.C_Str(), modelDir, true);
            if (mat.albedoMap != 0 && !mat.isGlass && !mat.isPaint)
            {
                if (tag == "carbon")
                    mat.albedo = glm::vec3(0.15f, 0.15f, 0.11f); // Dark tint that still shows the weave
                else if (tag == "trim" || tag == "rubber" || tag == "gloss_black")
                    mat.albedo = glm::vec3(0.12f, 0.12f, 0.13f); // Prevent greyscale grain maps from washing out
                else
                    mat.albedo = glm::vec3(1.0f); // Keep decals, plates, gauges, badges, and rotors true to texture
            }
        }
    }

    

    std::cout << "[Mat] \"" << mat.name << "\" | Tag=" << tag
              << " | Tris=" << numFaces
              << " | Kd=(" << kd.r << "," << kd.g << "," << kd.b << ")"
              << " | Tex=" << (mat.albedoMap ? "YES" : "NO") << std::endl;
    return mat;
}

// ==================== HELPERS ====================
struct RawMeshData
{
    std::vector<float> vertices; // 8 floats/vertex: pos(3), norm(3), uv(2)
    Material mat;
};

void processNode(aiNode *node, const aiScene *scene, const glm::mat4 &parentTransform,
                 const std::string &modelDir, std::vector<RawMeshData> &rawMeshes,
                 glm::vec3 &minBounds, glm::vec3 &maxBounds)
{
    glm::mat4 globalTransform = parentTransform * aiToGlm(node->mTransformation);
    glm::mat3 normalMat = glm::transpose(glm::inverse(glm::mat3(globalTransform)));

    for (unsigned int i = 0; i < node->mNumMeshes; i++)
    {
        aiMesh *aiM = scene->mMeshes[node->mMeshes[i]];
        RawMeshData raw;
        raw.vertices.reserve(aiM->mNumFaces * 3 * 8);
        raw.mat = classifyMaterial(scene->mMaterials[aiM->mMaterialIndex], modelDir, aiM->mNumFaces);

        for (unsigned int f = 0; f < aiM->mNumFaces; f++)
        {
            aiFace face = aiM->mFaces[f];
            for (unsigned int j = 0; j < face.mNumIndices; j++)
            {
                unsigned int idx = face.mIndices[j];

                glm::vec4 pos = globalTransform * glm::vec4(
                                                      aiM->mVertices[idx].x, aiM->mVertices[idx].y, aiM->mVertices[idx].z, 1.0f);

                minBounds = glm::min(minBounds, glm::vec3(pos));
                maxBounds = glm::max(maxBounds, glm::vec3(pos));

                glm::vec3 norm(0.0f, 1.0f, 0.0f);
                if (aiM->HasNormals())
                {
                    norm = glm::normalize(normalMat * glm::vec3(
                                                          aiM->mNormals[idx].x, aiM->mNormals[idx].y, aiM->mNormals[idx].z));
                }

                float u = 0.0f, v = 0.0f;
                if (aiM->mTextureCoords[0])
                {
                    u = aiM->mTextureCoords[0][idx].x;
                    v = aiM->mTextureCoords[0][idx].y;
                }

                raw.vertices.insert(raw.vertices.end(), {pos.x, pos.y, pos.z, norm.x, norm.y, norm.z, u, v});
            }
        }

        if (!raw.vertices.empty())
            rawMeshes.push_back(std::move(raw));
    }

    for (unsigned int i = 0; i < node->mNumChildren; i++)
        processNode(node->mChildren[i], scene, globalTransform, modelDir, rawMeshes, minBounds, maxBounds);
}

bool loadModel(const std::string &path, std::vector<Mesh> &outMeshes, ModelBounds &bounds, bool groundAndCenter = true)
{
    Assimp::Importer importer;
    const aiScene *scene = importer.ReadFile(
        path,
        aiProcess_Triangulate | aiProcess_JoinIdenticalVertices | aiProcess_GenSmoothNormals);

    if (!scene || scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE || !scene->mRootNode)
    {
        std::cout << "Assimp Error: " << importer.GetErrorString() << std::endl;
        return false;
    }

    std::string modelDir = std::filesystem::path(path).parent_path().string();
    std::vector<RawMeshData> rawMeshes;
    glm::vec3 minBounds(std::numeric_limits<float>::max());
    glm::vec3 maxBounds(std::numeric_limits<float>::lowest());

    processNode(scene->mRootNode, scene, glm::mat4(1.0f), modelDir, rawMeshes, minBounds, maxBounds);

    glm::vec3 offset(0.0f);
    if (groundAndCenter && !rawMeshes.empty())
    {
        offset.x = -(minBounds.x + maxBounds.x) * 0.5f;
        offset.y = -minBounds.y; // Snap lowest tire point directly onto y = 0.0
        offset.z = -(minBounds.z + maxBounds.z) * 0.5f;

        bounds.size = maxBounds - minBounds;
        bounds.halfWidth = bounds.size.x * 0.5f;
        bounds.height = bounds.size.y;
        bounds.halfLength = bounds.size.z * 0.5f;
        bounds.radius = glm::length(bounds.size) * 0.5f;
    }

    for (auto &raw : rawMeshes)
    {
        if (groundAndCenter)
        {
            for (size_t k = 0; k < raw.vertices.size(); k += 8)
            {
                raw.vertices[k + 0] += offset.x;
                raw.vertices[k + 1] += offset.y;
                raw.vertices[k + 2] += offset.z;
            }
        }

        Mesh mesh;
        mesh.vertexCount = static_cast<int>(raw.vertices.size() / 8);
        mesh.mat = raw.mat;

        glGenVertexArrays(1, &mesh.VAO);
        glGenBuffers(1, &mesh.VBO);
        glBindVertexArray(mesh.VAO);
        glBindBuffer(GL_ARRAY_BUFFER, mesh.VBO);
        glBufferData(GL_ARRAY_BUFFER, raw.vertices.size() * sizeof(float), raw.vertices.data(), GL_STATIC_DRAW);

        // Location 0: Position (3)
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void *)0);
        glEnableVertexAttribArray(0);
        // Location 1: Normal (3)
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void *)(3 * sizeof(float)));
        glEnableVertexAttribArray(1);
        // Location 2: UV TexCoords (2)
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void *)(6 * sizeof(float)));
        glEnableVertexAttribArray(2);

        outMeshes.push_back(mesh);
    }

    glBindVertexArray(0);
    std::cout << "Loaded " << outMeshes.size() << " meshes | Size: "
              << bounds.size.x << " x " << bounds.size.y << " x " << bounds.size.z << std::endl;
    return !outMeshes.empty();
}

unsigned int createShaderProgram(const char *vertSrc, const char *fragSrc)
{
    auto compile = [](GLenum type, const char *src)
    {
        unsigned int shader = glCreateShader(type);
        glShaderSource(shader, 1, &src, NULL);
        glCompileShader(shader);
        int success;
        char infoLog[1024];
        glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
        if (!success)
        {
            glGetShaderInfoLog(shader, 1024, NULL, infoLog);
            std::cout << "Shader Compile Error:\n"
                      << infoLog << std::endl;
        }
        return shader;
    };

    unsigned int vert = compile(GL_VERTEX_SHADER, vertSrc);
    unsigned int frag = compile(GL_FRAGMENT_SHADER, fragSrc);
    unsigned int prog = glCreateProgram();
    glAttachShader(prog, vert);
    glAttachShader(prog, frag);
    glLinkProgram(prog);

    int success;
    char infoLog[1024];
    glGetProgramiv(prog, GL_LINK_STATUS, &success);
    if (!success)
    {
        glGetProgramInfoLog(prog, 1024, NULL, infoLog);
        std::cout << "Shader Link Error:\n"
                  << infoLog << std::endl;
    }

    glDeleteShader(vert);
    glDeleteShader(frag);
    return prog;
}

unsigned int cubeVAO = 0, cubeVBO = 0;
void renderCube()
{
    if (cubeVAO == 0)
    {
        float vertices[] = {
            -1.0f, -1.0f, -1.0f, 1.0f, 1.0f, -1.0f, 1.0f, -1.0f, -1.0f,
            1.0f, 1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, 1.0f, -1.0f,
            -1.0f, -1.0f, 1.0f, 1.0f, -1.0f, 1.0f, 1.0f, 1.0f, 1.0f,
            1.0f, 1.0f, 1.0f, -1.0f, 1.0f, 1.0f, -1.0f, -1.0f, 1.0f,
            -1.0f, 1.0f, 1.0f, -1.0f, 1.0f, -1.0f, -1.0f, -1.0f, -1.0f,
            -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, 1.0f, -1.0f, 1.0f, 1.0f,
            1.0f, 1.0f, 1.0f, 1.0f, -1.0f, -1.0f, 1.0f, 1.0f, -1.0f,
            1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f, 1.0f, -1.0f, 1.0f,
            -1.0f, -1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f, -1.0f, 1.0f,
            1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f, -1.0f, -1.0f, -1.0f,
            -1.0f, 1.0f, -1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, -1.0f,
            1.0f, 1.0f, 1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f, 1.0f};
        glGenVertexArrays(1, &cubeVAO);
        glGenBuffers(1, &cubeVBO);
        glBindVertexArray(cubeVAO);
        glBindBuffer(GL_ARRAY_BUFFER, cubeVBO);
        glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void *)0);
    }
    glBindVertexArray(cubeVAO);
    glDrawArrays(GL_TRIANGLES, 0, 36);
    glBindVertexArray(0);
}

unsigned int quadVAO = 0, quadVBO = 0;
void renderQuad()
{
    if (quadVAO == 0)
    {
        float quadVertices[] = {
            -1.0f,
            1.0f,
            0.0f,
            0.0f,
            1.0f,
            -1.0f,
            -1.0f,
            0.0f,
            0.0f,
            0.0f,
            1.0f,
            1.0f,
            0.0f,
            1.0f,
            1.0f,
            1.0f,
            -1.0f,
            0.0f,
            1.0f,
            0.0f,
        };
        glGenVertexArrays(1, &quadVAO);
        glGenBuffers(1, &quadVBO);
        glBindVertexArray(quadVAO);
        glBindBuffer(GL_ARRAY_BUFFER, quadVBO);
        glBufferData(GL_ARRAY_BUFFER, sizeof(quadVertices), quadVertices, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void *)0);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void *)(3 * sizeof(float)));
    }
    glBindVertexArray(quadVAO);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray(0);
}

// ==================== MAIN ====================
int main()
{
    glfwInit();
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 5);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_SAMPLES, 4);

    GLFWwindow *window = glfwCreateWindow(1280, 720, "Photorealistic Automotive Renderer", NULL, NULL);
    if (window == NULL)
    {
        std::cout << "Failed to create GLFW window" << std::endl;
        glfwTerminate();
        return -1;
    }
    glfwMakeContextCurrent(window);
    glfwSetFramebufferSizeCallback(window, framebuffer_size_callback);
    glfwSetMouseButtonCallback(window, mouse_button_callback);
    glfwSetCursorPosCallback(window, cursor_pos_callback);
    glfwSetScrollCallback(window, scroll_callback);
    glfwSetKeyCallback(window, key_callback);

    if (!gladLoadGLLoader((GLADloadproc)glfwGetProcAddress))
    {
        std::cout << "Failed to initialize GLAD" << std::endl;
        return -1;
    }

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
    glEnable(GL_MULTISAMPLE);

    // Load 3D Car Model
    // if (!loadModel("D:/PhotorealisticRenderer/assets/models/mclaren/McLaren F1 1993 by Alex.Ka.obj", carMeshes, carBounds))
    // if (!loadModel("D:/PhotorealisticRenderer/assets/models/sayrx_datsun_240z/240z_sx.obj", carMeshes, carBounds))
    // if (!loadModel("D:/PhotorealisticRenderer/assets/models/nohesi_porsche_gt3rs_vlct/template.obj", carMeshes, carBounds))
    std::vector<Mesh> carMeshes;
    ModelBounds carBounds;

    if (!loadModel("D:/PhotorealisticRenderer/assets/models/nohesi_porsche_gt3rs_vlct/template.obj", carMeshes, carBounds))
    {
        std::cout << "Failed to load 3D model!" << std::endl;
        return -1;
    }
    camTarget = glm::vec3(0.0f, carBounds.height * 0.42f, 0.0f);
    camRadius = std::max(carBounds.radius * 2.2f, 3.5f);

    // Compile all shaders once
    unsigned int shaderProgram = createShaderProgram(vertexShaderSource, fragmentShaderSource);
    unsigned int equirectShader = createShaderProgram(cubemapVertSrc, equirectFragSrc);
    unsigned int irradianceShader = createShaderProgram(cubemapVertSrc, irradianceFragSrc);
    unsigned int prefilterShader = createShaderProgram(cubemapVertSrc, prefilterFragSrc);
    unsigned int brdfShader = createShaderProgram(brdfVertSrc, brdfFragSrc);
    unsigned int backgroundShader = createShaderProgram(backgroundVertSrc, backgroundFragSrc);
    unsigned int shadowDepthShader = createShaderProgram(shadowDepthVertSrc, shadowDepthFragSrc);
    unsigned int groundShader = createShaderProgram(groundVertSrc, groundFragSrc);

    // 1. Load HDR Equirectangular Environment Map
    stbi_set_flip_vertically_on_load(true);
    int hdrW, hdrH, nrComp;
    float *hdrData = stbi_loadf("D:/PhotorealisticRenderer/assets/hdr/environment.hdr", &hdrW, &hdrH, &nrComp, 3);
    if (!hdrData)
    {
        std::cout << "Failed to load HDR image! Check the path to environment.hdr." << std::endl;
        return -1;
    }
    unsigned int hdrTexture;
    glGenTextures(1, &hdrTexture);
    glBindTexture(GL_TEXTURE_2D, hdrTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB16F, hdrW, hdrH, 0, GL_RGB, GL_FLOAT, hdrData);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    stbi_image_free(hdrData);

    // Offscreen capture framebuffer
    unsigned int captureFBO, captureRBO;
    glGenFramebuffers(1, &captureFBO);
    glGenRenderbuffers(1, &captureRBO);
    glBindFramebuffer(GL_FRAMEBUFFER, captureFBO);
    glBindRenderbuffer(GL_RENDERBUFFER, captureRBO);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, 512, 512);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, captureRBO);

    glm::mat4 captureProjection = glm::perspective(glm::radians(90.0f), 1.0f, 0.1f, 10.0f);
    glm::mat4 captureViews[] = {
        glm::lookAt(glm::vec3(0), glm::vec3(1, 0, 0), glm::vec3(0, -1, 0)),
        glm::lookAt(glm::vec3(0), glm::vec3(-1, 0, 0), glm::vec3(0, -1, 0)),
        glm::lookAt(glm::vec3(0), glm::vec3(0, 1, 0), glm::vec3(0, 0, 1)),
        glm::lookAt(glm::vec3(0), glm::vec3(0, -1, 0), glm::vec3(0, 0, -1)),
        glm::lookAt(glm::vec3(0), glm::vec3(0, 0, 1), glm::vec3(0, -1, 0)),
        glm::lookAt(glm::vec3(0), glm::vec3(0, 0, -1), glm::vec3(0, -1, 0))};

    // 2. Equirectangular -> 512x512 Environment Cubemap
    unsigned int envCubemap;
    glGenTextures(1, &envCubemap);
    glBindTexture(GL_TEXTURE_CUBE_MAP, envCubemap);
    for (unsigned int i = 0; i < 6; ++i)
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, GL_RGB16F, 512, 512, 0, GL_RGB, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    glUseProgram(equirectShader);
    glUniform1i(glGetUniformLocation(equirectShader, "equirectangularMap"), 0);
    glUniformMatrix4fv(glGetUniformLocation(equirectShader, "projection"), 1, GL_FALSE, glm::value_ptr(captureProjection));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, hdrTexture);

    glViewport(0, 0, 512, 512);
    glBindFramebuffer(GL_FRAMEBUFFER, captureFBO);
    for (unsigned int i = 0; i < 6; ++i)
    {
        glUniformMatrix4fv(glGetUniformLocation(equirectShader, "view"), 1, GL_FALSE, glm::value_ptr(captureViews[i]));
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, envCubemap, 0);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        renderCube();
    }
    glBindTexture(GL_TEXTURE_CUBE_MAP, envCubemap);
    glGenerateMipmap(GL_TEXTURE_CUBE_MAP);

    // 3. Convolve Environment Cubemap -> 32x32 Diffuse Irradiance Map
    unsigned int irradianceMap;
    glGenTextures(1, &irradianceMap);
    glBindTexture(GL_TEXTURE_CUBE_MAP, irradianceMap);
    for (unsigned int i = 0; i < 6; ++i)
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, GL_RGB16F, 32, 32, 0, GL_RGB, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    glBindRenderbuffer(GL_RENDERBUFFER, captureRBO);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, 32, 32);

    glUseProgram(irradianceShader);
    glUniform1i(glGetUniformLocation(irradianceShader, "environmentMap"), 0);
    glUniformMatrix4fv(glGetUniformLocation(irradianceShader, "projection"), 1, GL_FALSE, glm::value_ptr(captureProjection));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_CUBE_MAP, envCubemap);

    glViewport(0, 0, 32, 32);
    for (unsigned int i = 0; i < 6; ++i)
    {
        glUniformMatrix4fv(glGetUniformLocation(irradianceShader, "view"), 1, GL_FALSE, glm::value_ptr(captureViews[i]));
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, irradianceMap, 0);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        renderCube();
    }

    // 4. Prefilter Environment Cubemap (5 Roughness Mip Levels)
    unsigned int prefilterMap;
    glGenTextures(1, &prefilterMap);
    glBindTexture(GL_TEXTURE_CUBE_MAP, prefilterMap);
    for (unsigned int i = 0; i < 6; ++i)
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, GL_RGB16F, 128, 128, 0, GL_RGB, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glGenerateMipmap(GL_TEXTURE_CUBE_MAP);

    glUseProgram(prefilterShader);
    glUniform1i(glGetUniformLocation(prefilterShader, "environmentMap"), 0);
    glUniformMatrix4fv(glGetUniformLocation(prefilterShader, "projection"), 1, GL_FALSE, glm::value_ptr(captureProjection));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_CUBE_MAP, envCubemap);

    unsigned int maxMipLevels = 5;
    for (unsigned int mip = 0; mip < maxMipLevels; ++mip)
    {
        unsigned int mipW = static_cast<unsigned int>(128 * std::pow(0.5, mip));
        unsigned int mipH = static_cast<unsigned int>(128 * std::pow(0.5, mip));
        glBindRenderbuffer(GL_RENDERBUFFER, captureRBO);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, mipW, mipH);
        glViewport(0, 0, mipW, mipH);

        float roughness = (float)mip / (float)(maxMipLevels - 1);
        glUniform1f(glGetUniformLocation(prefilterShader, "roughness"), roughness);
        for (unsigned int i = 0; i < 6; ++i)
        {
            glUniformMatrix4fv(glGetUniformLocation(prefilterShader, "view"), 1, GL_FALSE, glm::value_ptr(captureViews[i]));
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, prefilterMap, mip);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            renderCube();
        }
    }

    // 5. Generate 512x512 2D BRDF Integration LUT
    unsigned int brdfLUTTexture;
    glGenTextures(1, &brdfLUTTexture);
    glBindTexture(GL_TEXTURE_2D, brdfLUTTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RG16F, 512, 512, 0, GL_RG, GL_FLOAT, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    glBindRenderbuffer(GL_RENDERBUFFER, captureRBO);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, 512, 512);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, brdfLUTTexture, 0);
    glViewport(0, 0, 512, 512);
    glUseProgram(brdfShader);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    renderQuad();

    // Restore default framebuffer and viewport
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    int scrWidth, scrHeight;
    glfwGetFramebufferSize(window, &scrWidth, &scrHeight);
    glViewport(0, 0, scrWidth, scrHeight);

    // Bind static texture unit slots once
    glUseProgram(shaderProgram);
    glUniform1i(glGetUniformLocation(shaderProgram, "irradianceMap"), 0);
    glUniform1i(glGetUniformLocation(shaderProgram, "prefilterMap"), 1);
    glUniform1i(glGetUniformLocation(shaderProgram, "brdfLUT"), 2);
    glUniform1i(glGetUniformLocation(shaderProgram, "albedoMap"), 3);

    glUseProgram(groundShader);
    glUniform1i(glGetUniformLocation(groundShader, "shadowMap"), 0);

    glUseProgram(backgroundShader);
    glUniform1i(glGetUniformLocation(backgroundShader, "environmentMap"), 0);

    float lastFrameTime = static_cast<float>(glfwGetTime());

    // Shadow Map Framebuffer (2048x2048)
    const unsigned int SHADOW_RES = 2048;
    unsigned int shadowFBO, shadowMap;
    glGenFramebuffers(1, &shadowFBO);
    glGenTextures(1, &shadowMap);
    glBindTexture(GL_TEXTURE_2D, shadowMap);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT, SHADOW_RES, SHADOW_RES, 0, GL_DEPTH_COMPONENT, GL_FLOAT, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
    float borderColor[] = {1.0f, 1.0f, 1.0f, 1.0f};
    glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, borderColor);

    glBindFramebuffer(GL_FRAMEBUFFER, shadowFBO);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, shadowMap, 0);
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    // Ground Shadow-Catcher Quad at y = 0.0
    float gSize = std::max(carBounds.radius * 3.5f, 8.0f);
    float groundVerts[] = {
        -gSize, 0.0f, -gSize, -gSize, 0.0f, gSize, gSize, 0.0f, gSize,
        -gSize, 0.0f, -gSize, gSize, 0.0f, gSize, gSize, 0.0f, -gSize};
    unsigned int groundVAO, groundVBO;
    glGenVertexArrays(1, &groundVAO);
    glGenBuffers(1, &groundVBO);
    glBindVertexArray(groundVAO);
    glBindBuffer(GL_ARRAY_BUFFER, groundVBO);
    glBufferData(GL_ARRAY_BUFFER, sizeof(groundVerts), groundVerts, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void *)0);
    glEnableVertexAttribArray(0);
    glBindVertexArray(0);

    // ==================== RENDER LOOP ====================
    while (!glfwWindowShouldClose(window))
    {
        if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS)
            glfwSetWindowShouldClose(window, true);

        glClearColor(0.1f, 0.1f, 0.15f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        float currentTime = static_cast<float>(glfwGetTime());
        float deltaTime = currentTime - lastFrameTime;
        lastFrameTime = currentTime;

        if (autoRotate)
            carAngle += deltaTime * 0.4f;

        // Compute camera position from spherical coordinates
        float yawRad = glm::radians(camYaw);
        float pitchRad = glm::radians(camPitch);
        glm::vec3 cameraPos(
            camTarget.x + camRadius * std::cos(pitchRad) * std::cos(yawRad),
            camTarget.y + camRadius * std::sin(pitchRad),
            camTarget.z + camRadius * std::cos(pitchRad) * std::sin(yawRad));

        float aspect = (g_scrHeight > 0) ? static_cast<float>(g_scrWidth) / static_cast<float>(g_scrHeight) : 16.0f / 9.0f;
        glm::mat4 projection = glm::perspective(glm::radians(45.0f), aspect, 0.1f, 100.0f);
        glm::mat4 view = glm::lookAt(cameraPos, camTarget, glm::vec3(0.0f, 1.0f, 0.0f));
        glm::mat4 model = glm::rotate(glm::mat4(1.0f), carAngle, glm::vec3(0.0f, 1.0f, 0.0f));

        // 1. Render Car with PBR + IBL
        // Helper lambda to bind a mesh's material uniforms and draw it
        auto drawMesh = [&](const Mesh &mesh)
        {
            glm::vec3 drawAlbedo = mesh.mat.albedo;
            float drawMetallic = mesh.mat.metallic;
            float drawRoughness = mesh.mat.roughness;
            bool useTex = (mesh.mat.albedoMap != 0);

            if (mesh.mat.isPaint && g_paintPreset > 0)
            {
                useTex = false; // Override livery texture to inspect pure paint presets
                if (g_paintPreset == 1)
                {
                    drawAlbedo = glm::vec3(0.58f, 0.018f, 0.018f);
                    drawMetallic = 0.52f;
                    drawRoughness = 0.26f;
                } // Guards Red
                else if (g_paintPreset == 2)
                {
                    drawAlbedo = glm::vec3(0.015f, 0.16f, 0.48f);
                    drawMetallic = 0.55f;
                    drawRoughness = 0.24f;
                } // Shark Blue
                else if (g_paintPreset == 3)
                {
                    drawAlbedo = glm::vec3(0.62f, 0.64f, 0.67f);
                    drawMetallic = 0.85f;
                    drawRoughness = 0.22f;
                } // GT Silver
                else if (g_paintPreset == 4)
                {
                    drawAlbedo = glm::vec3(0.18f, 0.55f, 0.03f);
                    drawMetallic = 0.45f;
                    drawRoughness = 0.25f;
                } // Acid Green
            }

            glUniform3fv(glGetUniformLocation(shaderProgram, "albedo"), 1, glm::value_ptr(drawAlbedo));
            glUniform1f(glGetUniformLocation(shaderProgram, "metallic"), drawMetallic);
            glUniform1f(glGetUniformLocation(shaderProgram, "roughness"), drawRoughness);
            glUniform1f(glGetUniformLocation(shaderProgram, "ao"), mesh.mat.ao);
            glUniform1f(glGetUniformLocation(shaderProgram, "clearcoat"), mesh.mat.clearcoat);
            glUniform1f(glGetUniformLocation(shaderProgram, "clearcoatRoughness"), mesh.mat.clearcoatRough);
            glUniform1f(glGetUniformLocation(shaderProgram, "opacity"), mesh.mat.opacity);
            glUniform1i(glGetUniformLocation(shaderProgram, "isGlass"), mesh.mat.isGlass ? 1 : 0);
            glUniform1i(glGetUniformLocation(shaderProgram, "hasAlbedoMap"), useTex ? 1 : 0);
            glUniform3fv(glGetUniformLocation(shaderProgram, "emissive"), 1, glm::value_ptr(mesh.mat.emissive));

            if (useTex)
            {
                glActiveTexture(GL_TEXTURE3);
                glBindTexture(GL_TEXTURE_2D, mesh.mat.albedoMap);
            }
            if (mesh.mat.albedoMap != 0)
            {
                glActiveTexture(GL_TEXTURE3);
                glBindTexture(GL_TEXTURE_2D, mesh.mat.albedoMap);
            }

            glBindVertexArray(mesh.VAO);
            glDrawArrays(GL_TRIANGLES, 0, mesh.vertexCount);
        };

        // Shared PBR shader setup
        glm::vec3 lightPos(carBounds.radius * 1.1f, carBounds.radius * 2.4f, carBounds.radius * 1.4f);
        float orthoExtent = std::max(carBounds.radius * 1.5f, 3.0f);
        glm::mat4 lightProj = glm::ortho(-orthoExtent, orthoExtent, -orthoExtent, orthoExtent, 0.5f, carBounds.radius * 8.0f);
        glm::mat4 lightView = glm::lookAt(lightPos, glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
        glm::mat4 lightSpaceMatrix = lightProj * lightView;

        // PASS 0: Render car silhouette into 2048x2048 Shadow Map
        glViewport(0, 0, SHADOW_RES, SHADOW_RES);
        glBindFramebuffer(GL_FRAMEBUFFER, shadowFBO);
        glClear(GL_DEPTH_BUFFER_BIT);
        glUseProgram(shadowDepthShader);
        glUniformMatrix4fv(glGetUniformLocation(shadowDepthShader, "lightSpaceMatrix"), 1, GL_FALSE, glm::value_ptr(lightSpaceMatrix));
        glUniformMatrix4fv(glGetUniformLocation(shadowDepthShader, "model"), 1, GL_FALSE, glm::value_ptr(model));
        for (const auto &mesh : carMeshes)
        {
            if (!mesh.mat.isGlass)
            {
                glBindVertexArray(mesh.VAO);
                glDrawArrays(GL_TRIANGLES, 0, mesh.vertexCount);
            }
        }

        // Restore main window framebuffer & viewport
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, g_scrWidth, g_scrHeight);
        glClearColor(0.1f, 0.1f, 0.15f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        // PASS 0: Rebind PBR shader and draw all opaque meshes
        glUseProgram(shaderProgram);
        glUniformMatrix4fv(glGetUniformLocation(shaderProgram, "model"), 1, GL_FALSE, glm::value_ptr(model));
        glUniformMatrix4fv(glGetUniformLocation(shaderProgram, "view"), 1, GL_FALSE, glm::value_ptr(view));
        glUniformMatrix4fv(glGetUniformLocation(shaderProgram, "projection"), 1, GL_FALSE, glm::value_ptr(projection));
        glUniform3fv(glGetUniformLocation(shaderProgram, "camPos"), 1, glm::value_ptr(cameraPos));
        glUniform3fv(glGetUniformLocation(shaderProgram, "lightPos"), 1, glm::value_ptr(lightPos));
        glUniform3f(glGetUniformLocation(shaderProgram, "lightColor"), 300.0f, 300.0f, 300.0f);

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_CUBE_MAP, irradianceMap);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_CUBE_MAP, prefilterMap);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, brdfLUTTexture);

        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);
        for (const auto &mesh : carMeshes)
        {
            if (!mesh.mat.isGlass)
                drawMesh(mesh);
        }

        // PASS 1: Draw Skybox behind opaque geometry
        glDepthMask(GL_FALSE);
        glUseProgram(backgroundShader);
        glUniformMatrix4fv(glGetUniformLocation(backgroundShader, "view"), 1, GL_FALSE, glm::value_ptr(view));
        glUniformMatrix4fv(glGetUniformLocation(backgroundShader, "projection"), 1, GL_FALSE, glm::value_ptr(projection));
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_CUBE_MAP, envCubemap);
        renderCube();

        // PASS 3: Shadow-Catcher Ground Plane (drawn over skybox, occluded by opaque car)
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_FALSE);
        glUseProgram(groundShader);
        glUniformMatrix4fv(glGetUniformLocation(groundShader, "view"), 1, GL_FALSE, glm::value_ptr(view));
        glUniformMatrix4fv(glGetUniformLocation(groundShader, "projection"), 1, GL_FALSE, glm::value_ptr(projection));
        glUniformMatrix4fv(glGetUniformLocation(groundShader, "lightSpaceMatrix"), 1, GL_FALSE, glm::value_ptr(lightSpaceMatrix));
        glm::mat4 invModel = glm::inverse(model);
        glUniformMatrix4fv(glGetUniformLocation(groundShader, "invCarModel"), 1, GL_FALSE, glm::value_ptr(invModel));
        glUniform2f(glGetUniformLocation(groundShader, "carHalfExtents"), carBounds.halfWidth, carBounds.halfLength);
        glUniform1f(glGetUniformLocation(groundShader, "groundRadius"), gSize);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, shadowMap);
        glBindVertexArray(groundVAO);
        glDrawArrays(GL_TRIANGLES, 0, 6);

        // PASS 4: Draw transparent glass meshes over interior + skybox
        glUseProgram(shaderProgram);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_CUBE_MAP, irradianceMap);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_CUBE_MAP, prefilterMap);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, brdfLUTTexture);

        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        for (const auto &mesh : carMeshes)
        {
            if (mesh.mat.isGlass)
                drawMesh(mesh);
        }

        // CRITICAL: Restore depth writes before the next frame's glClear
        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);

        glfwSwapBuffers(window);
        glfwPollEvents();
    }

    glfwTerminate();
    return 0;
}