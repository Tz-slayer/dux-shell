#version 440

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec2 inUv;
layout(location = 2) in vec4 inColor;
layout(location = 3) in vec4 inDarkColor;

layout(location = 0) out vec2 vUv;
layout(location = 1) out vec4 vColor;
layout(location = 2) out vec4 vDarkColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    mat4 mvp;
    float qt_Opacity;
    float layerOpacity;
    float twoColor;
    float premulTexture;
    float effectMode;
    float uvAspect;
    float pad1;
    float pad2;
    vec4 effectA;
    vec4 effectB;
    vec4 effectC;
    vec4 effectD;
    vec4 effectE;
    vec4 effectF;
};

void main()
{
    vUv = inUv;
    vColor = inColor;
    vDarkColor = inDarkColor;
    vec4 p = mvp * vec4(inPos, 1.0);
    gl_Position = qt_Matrix * vec4(p.x, p.y, 0.0, p.w);
}
