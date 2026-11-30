#version 460 core
#include "general/common.glsl"

float gridSize = 100.f;
float gridCellSize = 0.25f;
vec4 origin = vec4(0.f);
vec4 gridColorThin = vec4(0.5, 0.5, 0.5, 1.0);
vec4 gridColorThick = vec4(0.0, 0.0, 0.0, 1.0);
const vec3 pos[4] = vec3[4](
    vec3(-1.0, 0.0, -1.0),
    vec3(1.0, 0.0, -1.0),
    vec3(1.0, 0.0, 1.0),
    vec3(-1.0, 0.0, 1.0)
); 
const int indices[6] = int[6](0, 1, 2, 2, 3, 0);

layout(location = 0) out vec2 uv;
layout(location = 1) out vec2 outCamPos;

void main(){
   vec3 cameraPos = ubo.inverceViewMatrix[3].xyz;
   mat4 MVP = ubo.projectionMatrix * ubo.viewMatrix * mat4(1.f);
   int idx = indices[gl_VertexIndex];
   vec3 position = pos[idx] * gridSize;
   position.x += cameraPos.x;
   position.z += cameraPos.z;
   position += origin.xyz;
   outCamPos = cameraPos.xz;
   gl_Position = MVP * vec4(position, 1.0);
   uv = position.xz;
}