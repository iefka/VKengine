#version 460 core
#include "general/common.glsl"

float gridSize = 100.f;
float gridCellSize = 0.25f;
const float gridMinPixelsBetweenCells = 2.f;
vec4 origin = vec4(0.f);
vec4 gridColorThin = vec4(0.5, 0.5, 0.5, 1.0);
vec4 gridColorThick = vec4(0.0, 0.0, 0.0, 1.0);

layout(location = 0) in vec2 inUv;
layout(location = 1) in vec2 inCamPos;

layout(location = 0) out vec4 outColor;

float log10(float x){
    return log(x) / log(10);
}
float satF(float x){
    return clamp(x,0.f,1.f);
}
vec2 satV(vec2 x){
    return clamp(x,vec2(0.f),vec2(1.f));
}
float max2(vec2 v){
    return max(v.x, v.y);
}

vec4 gridColor(vec2 uv, vec2 camPos){
    vec2 dudv = vec2(length(vec2(dFdx(uv.x), dFdy(uv.x))),
                     length(vec2(dFdx(uv.y), dFdy(uv.y))) );
    float lodLevel = max(0.f, 
        log10(
            (length(dudv) * gridMinPixelsBetweenCells) / gridCellSize
        ) + 1.f 
    );
    float lodFade = fract(lodLevel);

    float lod0 = gridCellSize * pow(10.f, floor(lodLevel));
    float lod1 = lod0 * 10;
    float lod2 = lod1 * 10;

    //increase lines coverage for Anti-aliasing
    dudv *= 4.0;
    uv += dudv * 0.5;

    float lod0a = max2(vec2(1.0) - 
        abs(
            satV(
                mod(uv, lod0) / dudv
            ) * 2.f - vec2(1.f)
        )
    );
    float lod1a = max2(vec2(1.0) - 
        abs(
            satV(
                mod(uv, lod1) / dudv
            ) * 2.f - vec2(1.f)
        )
    );
     float lod2a = max2(vec2(1.0) - 
        abs(
            satV(
                mod(uv, lod2) / dudv
            ) * 2.f - vec2(1.f)
        )
    );

    vec4 c = lod2a > 0.f?
        gridColorThick : lod1a > 0.f?  
            mix(gridColorThick, gridColorThin, lodFade) : gridColorThin;

    uv -= camPos;
    float opacityFalloff = (1.f - satF(length(uv) / gridSize));

    c.a *= lod2a > 0.f ?
    lod2a : lod1a > 0.f ? lod1a : (lod0a * (1.f - lodFade));
    c.a *= opacityFalloff;
    return c;
}

void main(){
 outColor = gridColor(inUv,inCamPos);
}