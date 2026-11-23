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

void framebuffer_size_callback(GLFWwindow *window, int width, int height)
{
    glViewport(0, 0, width, height);
}

// ==================== PBR SHADERS ====================
const char *vertexShaderSource = R"(#version 450 core
layout (location = 0) in vec3 aPos;
layout (location = 1) in vec3 aNormal;

out vec3 Normal;
out vec3 WorldPos;

uniform mat4 model;
uniform mat4 view;
uniform mat4 projection;

void main()
{
    WorldPos = vec3(model * vec4(aPos, 1.0));
    Normal = mat3(transpose(inverse(model))) * aNormal;
    gl_Position = projection * view * vec4(WorldPos, 1.0);
}
)";

const char *fragmentShaderSource = R"(#version 450 core
out vec4 FragColor;

in vec3 Normal;
in vec3 WorldPos;

// Base PBR Material Parameters
uniform vec3 albedo;
uniform float metallic;
uniform float roughness;
uniform float ao;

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
        color = color / (color + vec3(1.0));
        color = pow(color, vec3(1.0 / 2.2));

        // More transparent straight-on, mirror-like at grazing angles
        float finalAlpha = clamp(opacity + F_glass.r * (1.0 - opacity), 0.0, 1.0);
        FragColor = vec4(color, finalAlpha);
        return;
    }

    // ==================== OPAQUE + CLEAR COAT PBR PATH ====================
    vec3 F0 = mix(vec3(0.04), albedo, metallic);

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
        vec3 baseBRDF = kD * albedo / PI + baseSpec;

        // Clear Coat Layer (dielectric IOR 1.5 -> F0 = 0.04)
        float Dc = DistributionGGX(N, H, clearcoatRoughness);
        float Gc = GeometrySmith(N, V, L, clearcoatRoughness);
        float Fc = FresnelSchlick(max(dot(H, V), 0.0), vec3(0.04)).r * clearcoat;
        float ccSpec = (Dc * Gc * Fc) / (4.0 * NdotV * NdotL + 0.0001);

        // Energy conservation: clear coat absorbs/reflects before light hits base paint
        Lo += (baseBRDF * (1.0 - Fc) + vec3(ccSpec)) * radiance * NdotL;
    }

    // 2. Image-Based Lighting (Base Layer)
    vec3 F_ibl = FresnelSchlickRoughness(NdotV, F0, roughness);
    vec3 kD_ibl = (1.0 - F_ibl) * (1.0 - metallic);
    vec3 irradiance = texture(irradianceMap, N).rgb;
    vec3 diffuse = irradiance * albedo;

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
    vec3 color = ambient + Lo;

    // 4. HDR Tone Mapping and Gamma Correction
    color = color / (color + vec3(1.0));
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
void main() {
    vec3 envColor = textureLod(environmentMap, WorldPos, 0.0).rgb;
    envColor = envColor / (envColor + vec3(1.0));
    envColor = pow(envColor, vec3(1.0 / 2.2));
    FragColor = vec4(envColor, 1.0);
}
)";

struct Material
{
    std::string name;
    glm::vec3 albedo = glm::vec3(0.5f);
    float metallic = 0.0f;
    float roughness = 0.5f;
    float ao = 1.0f;
    float clearcoat = 0.0f;
    float clearcoatRough = 0.04f;
    float opacity = 1.0f;
    bool isGlass = false;
};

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

Material classifyMaterial(aiMaterial *aiMat)
{
    Material mat;
    aiString rawName;
    aiMat->Get(AI_MATKEY_NAME, rawName);
    mat.name = rawName.C_Str();
    std::string lower = toLower(mat.name);

    // Read base diffuse color and opacity from the .mtl file
    aiColor3D kd(0.5f, 0.5f, 0.5f);
    aiMat->Get(AI_MATKEY_COLOR_DIFFUSE, kd);
    // Convert sRGB color from .mtl into linear space for PBR
    glm::vec3 mtlColor(
        std::pow(std::clamp(kd.r, 0.0f, 1.0f), 2.2f),
        std::pow(std::clamp(kd.g, 0.0f, 1.0f), 2.2f),
        std::pow(std::clamp(kd.b, 0.0f, 1.0f), 2.2f));

    float aiOpacity = 1.0f;
    aiMat->Get(AI_MATKEY_OPACITY, aiOpacity);

    std::string category = "Default";

    if (containsAny(lower, {"glass", "window", "windshield", "lens", "headlight_glass", "transparent"}) || aiOpacity < 0.95f)
    {
        category = "Glass";
        mat.albedo = glm::vec3(0.06f, 0.09f, 0.11f); // Subtle automotive tint
        mat.metallic = 0.0f;
        mat.roughness = 0.02f;
        mat.opacity = 0.28f;
        mat.isGlass = true;
    }
    else if (containsAny(lower, {"tire", "tyre", "rubber"}))
    {
        category = "Rubber";
        mat.albedo = glm::vec3(0.025f, 0.025f, 0.028f);
        mat.metallic = 0.0f;
        mat.roughness = 0.80f;
        mat.clearcoat = 0.0f;
    }
    else if (containsAny(lower, {"chrome", "metal", "rim", "wheel", "exhaust", "disc", "rotor", "steel", "alum", "silver"}))
    {
        category = "Chrome/Metal";
        mat.albedo = glm::vec3(0.85f, 0.86f, 0.88f);
        mat.metallic = 0.96f;
        mat.roughness = 0.14f;
        mat.clearcoat = 0.0f;
    }
    else if (containsAny(lower, {"carbon"}))
    {
        category = "Carbon Fiber";
        mat.albedo = glm::vec3(0.04f, 0.04f, 0.045f);
        mat.metallic = 0.15f;
        mat.roughness = 0.35f;
        mat.clearcoat = 0.8f;
        mat.clearcoatRough = 0.06f;
    }
    else if (containsAny(lower, {"paint", "body", "carpaint", "chassis", "exterior", "coat", "shell", "livery", "red", "blue", "yellow"}))
    {
        category = "Car Paint (Clear Coat)";
        mat.albedo = glm::vec3(0.65f, 0.02f, 0.02f); // Deep metallic crimson (swap for mtlColor to keep original)
        mat.metallic = 0.80f;
        mat.roughness = 0.28f; // Slightly rougher metallic flake base layer
        mat.clearcoat = 1.0f;  // Glossy dielectric lacquer on top
        mat.clearcoatRough = 0.04f;
    }
    else if (containsAny(lower, {"interior", "plastic", "trim", "grille", "grill", "seat", "matte", "black", "dash", "vent"}))
    {
        category = "Trim/Interior";
        mat.albedo = glm::vec3(0.04f, 0.04f, 0.04f);
        mat.metallic = 0.05f;
        mat.roughness = 0.55f;
        mat.clearcoat = 0.0f;
    }
    else
    {
        mat.albedo = mtlColor;
        mat.metallic = 0.2f;
        mat.roughness = 0.4f;
        mat.clearcoat = 0.0f;
    }

    std::cout << "[Material] \"" << mat.name << "\" -> " << category << std::endl;
    return mat;
}

// ==================== HELPERS ====================
bool loadModel(const std::string &path, std::vector<Mesh> &outMeshes)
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

    for (unsigned int i = 0; i < scene->mNumMeshes; i++)
    {
        aiMesh *aiM = scene->mMeshes[i];
        std::vector<float> vertices;
        vertices.reserve(aiM->mNumFaces * 3 * 6);

        for (unsigned int f = 0; f < aiM->mNumFaces; f++)
        {
            aiFace face = aiM->mFaces[f];
            for (unsigned int j = 0; j < face.mNumIndices; j++)
            {
                unsigned int index = face.mIndices[j];

                vertices.push_back(aiM->mVertices[index].x);
                vertices.push_back(aiM->mVertices[index].y);
                vertices.push_back(aiM->mVertices[index].z);

                if (aiM->HasNormals())
                {
                    vertices.push_back(aiM->mNormals[index].x);
                    vertices.push_back(aiM->mNormals[index].y);
                    vertices.push_back(aiM->mNormals[index].z);
                }
                else
                {
                    vertices.push_back(0.0f);
                    vertices.push_back(1.0f);
                    vertices.push_back(0.0f);
                }
            }
        }

        if (vertices.empty())
            continue;

        Mesh mesh;
        mesh.vertexCount = static_cast<int>(vertices.size() / 6);
        mesh.mat = classifyMaterial(scene->mMaterials[aiM->mMaterialIndex]);

        glGenVertexArrays(1, &mesh.VAO);
        glGenBuffers(1, &mesh.VBO);

        glBindVertexArray(mesh.VAO);
        glBindBuffer(GL_ARRAY_BUFFER, mesh.VBO);
        glBufferData(GL_ARRAY_BUFFER, vertices.size() * sizeof(float), vertices.data(), GL_STATIC_DRAW);

        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void *)0);
        glEnableVertexAttribArray(0);

        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void *)(3 * sizeof(float)));
        glEnableVertexAttribArray(1);

        outMeshes.push_back(mesh);
    }

    glBindVertexArray(0);
    std::cout << "Loaded " << outMeshes.size() << " sub-meshes." << std::endl;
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

    GLFWwindow *window = glfwCreateWindow(1280, 720, "Photorealistic Automotive Renderer", NULL, NULL);
    if (window == NULL)
    {
        std::cout << "Failed to create GLFW window" << std::endl;
        glfwTerminate();
        return -1;
    }
    glfwMakeContextCurrent(window);
    glfwSetFramebufferSizeCallback(window, framebuffer_size_callback);

    if (!gladLoadGLLoader((GLADloadproc)glfwGetProcAddress))
    {
        std::cout << "Failed to initialize GLAD" << std::endl;
        return -1;
    }

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);

    // Load 3D Car Model
    std::vector<Mesh> carMeshes;
    //if (!loadModel("D:/PhotorealisticRenderer/assets/models/mclaren/McLaren F1 1993 by Alex.Ka.obj", carMeshes))
    //if (!loadModel("D:/PhotorealisticRenderer/assets/models/nissan/Nissan S30.obj", carMeshes))
    if (!loadModel("D:/PhotorealisticRenderer/assets/models/porshe_992_gt3_cup/porsche_922_gt3_cup.obj", carMeshes))
    {
        std::cout << "Failed to load 3D model!" << std::endl;
        return -1;
    }
    

    // Compile all shaders once
    unsigned int shaderProgram = createShaderProgram(vertexShaderSource, fragmentShaderSource);
    unsigned int equirectShader = createShaderProgram(cubemapVertSrc, equirectFragSrc);
    unsigned int irradianceShader = createShaderProgram(cubemapVertSrc, irradianceFragSrc);
    unsigned int prefilterShader = createShaderProgram(cubemapVertSrc, prefilterFragSrc);
    unsigned int brdfShader = createShaderProgram(brdfVertSrc, brdfFragSrc);
    unsigned int backgroundShader = createShaderProgram(backgroundVertSrc, backgroundFragSrc);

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

    glUseProgram(backgroundShader);
    glUniform1i(glGetUniformLocation(backgroundShader, "environmentMap"), 0);

    // ==================== RENDER LOOP ====================
    while (!glfwWindowShouldClose(window))
    {
        if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS)
            glfwSetWindowShouldClose(window, true);

        glClearColor(0.1f, 0.1f, 0.15f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        glm::vec3 cameraPos(0.0f, 2.0f, 5.0f);
        glm::mat4 projection = glm::perspective(glm::radians(45.0f), 1280.0f / 720.0f, 0.1f, 100.0f);
        glm::mat4 view = glm::lookAt(cameraPos, glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
        glm::mat4 model = glm::mat4(1.0f);
        model = glm::rotate(model, (float)glfwGetTime() * 0.5f, glm::vec3(0.0f, 1.0f, 0.0f));

        // 1. Render Car with PBR + IBL
        // Helper lambda to bind a mesh's material uniforms and draw it
        auto drawMesh = [&](const Mesh &mesh)
        {
            glUniform3fv(glGetUniformLocation(shaderProgram, "albedo"), 1, glm::value_ptr(mesh.mat.albedo));
            glUniform1f(glGetUniformLocation(shaderProgram, "metallic"), mesh.mat.metallic);
            glUniform1f(glGetUniformLocation(shaderProgram, "roughness"), mesh.mat.roughness);
            glUniform1f(glGetUniformLocation(shaderProgram, "ao"), mesh.mat.ao);
            glUniform1f(glGetUniformLocation(shaderProgram, "clearcoat"), mesh.mat.clearcoat);
            glUniform1f(glGetUniformLocation(shaderProgram, "clearcoatRoughness"), mesh.mat.clearcoatRough);
            glUniform1f(glGetUniformLocation(shaderProgram, "opacity"), mesh.mat.opacity);
            glUniform1i(glGetUniformLocation(shaderProgram, "isGlass"), mesh.mat.isGlass ? 1 : 0);

            glBindVertexArray(mesh.VAO);
            glDrawArrays(GL_TRIANGLES, 0, mesh.vertexCount);
        };

        // Shared PBR shader setup
        glUseProgram(shaderProgram);
        glUniformMatrix4fv(glGetUniformLocation(shaderProgram, "model"), 1, GL_FALSE, glm::value_ptr(model));
        glUniformMatrix4fv(glGetUniformLocation(shaderProgram, "view"), 1, GL_FALSE, glm::value_ptr(view));
        glUniformMatrix4fv(glGetUniformLocation(shaderProgram, "projection"), 1, GL_FALSE, glm::value_ptr(projection));
        glUniform3fv(glGetUniformLocation(shaderProgram, "camPos"), 1, glm::value_ptr(cameraPos));
        glUniform3f(glGetUniformLocation(shaderProgram, "lightPos"), 0.0f, 5.0f, 5.0f);
        glUniform3f(glGetUniformLocation(shaderProgram, "lightColor"), 300.0f, 300.0f, 300.0f);

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_CUBE_MAP, irradianceMap);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_CUBE_MAP, prefilterMap);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, brdfLUTTexture);

        // PASS 1: Draw all opaque meshes (body paint, tires, rims, interior)
        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);
        for (const auto &mesh : carMeshes)
        {
            if (!mesh.mat.isGlass)
                drawMesh(mesh);
        }

        // PASS 2: Draw Skybox behind opaque geometry
        glDepthMask(GL_FALSE);
        glUseProgram(backgroundShader);
        glUniformMatrix4fv(glGetUniformLocation(backgroundShader, "view"), 1, GL_FALSE, glm::value_ptr(view));
        glUniformMatrix4fv(glGetUniformLocation(backgroundShader, "projection"), 1, GL_FALSE, glm::value_ptr(projection));
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_CUBE_MAP, envCubemap);
        renderCube();

        // PASS 3: Draw transparent glass meshes over interior + skybox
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