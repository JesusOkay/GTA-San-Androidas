#pragma once

// Snapdragon GSR 2 (temporal) fragment shaders: the mobile 2-pass
// fragment-shader variant, shared by the GLES (ANGLE) and native Vulkan
// backends. Each pass is ONE body; sgsr2_fragment() prepends the per-API
// declarations (samplers, parameter block, varyings) so the GLES uniform path
// and the Vulkan push-constant path cannot drift apart. Header-only so the
// Linux tests (glslangValidator, both APIs) include it without a GL/VK dep.
//
// Texture rows are D3D top-first at v=0 on both backends; the quad never
// mirrors. REQUEST_NDC_Y_UP is baked on (both backends keep D3D-style NDC:
// y up, depth [0,1] non-reversed). SGSR2: Qualcomm, BSD-3-Clause
// (THIRD_PARTY_SGSR2.md documents provenance and the mechanical adaptations).

#include <string>

namespace ma::gfx::upscale_glsl {

enum class Sgsr2Pass { Convert, Upscale };

inline constexpr const char* kSgsr2ConvertBody = R"(
vec2 decodeVelocityFromTexture(vec2 ev) {
    const float inv_div = 1.0f / (0.499f * 0.5f);
    vec2 dv;
    dv.xy = ev.xy * inv_div - 32767.0f / 65535.0f * inv_div;
    //dv.z = uintBitsToFloat((uint(round(ev.z * 65535.0f)) << 16) | uint(round(ev.w * 65535.0f)));
    return dv;
}

void main()
{
    uvec2 InputPos = uvec2(v_uv * P_renderSize);
    vec2 gatherCoord = v_uv - vec2(0.5) * P_renderSizeRcp;

    // texture gather to find nearest depth
    //      a  b  c  d
    //      e  f  g  h
    //      i  j  k  l
    //      m  n  o  p
    //btmLeft mnji
    //btmRight oplk
    //topLeft  efba
    //topRight ghdc

    vec4 btmLeft = textureGather(T_depth, gatherCoord, 0);
    vec2 v10 = vec2(P_renderSizeRcp.x * 2.0f, 0.0);
    vec4 btmRight = textureGather(T_depth,(gatherCoord+v10), 0);
    vec2 v12 = vec2(0.0, P_renderSizeRcp.y * 2.0f);
    vec4 topLeft = textureGather(T_depth,(gatherCoord+v12), 0);
    vec2 v14 = vec2(P_renderSizeRcp.x * 2.0f, P_renderSizeRcp.y * 2.0f);
    vec4 topRight = textureGather(T_depth,(gatherCoord+v14), 0);
    float maxC = min(min(min(btmLeft.z,btmRight.w),topLeft.y),topRight.x);
    float btmLeft4 = min(min(min(btmLeft.y,btmLeft.x),btmLeft.z),btmLeft.w);
    float btmLeftMax9 = min(topLeft.x,min(min(maxC,btmLeft4),btmRight.x));

    float depthclip = 0.0;
    if (maxC < 1.0 - 1.0e-05f)
    {
        float btmRight4 = min(min(min(btmRight.y,btmRight.x),btmRight.z),btmRight.w);
        float topLeft4 = min(min(min(topLeft.y,topLeft.x),topLeft.z),topLeft.w);
        float topRight4 = min(min(min(topRight.y,topRight.x),topRight.z),topRight.w);

        float Wdepth = 0.0;
        float Ksep = 1.37e-05f;
        float Kfov = P_cameraFovAngleHor;
        float diagonal_length = length(P_renderSize);
        float Ksep_Kfov_diagonal = Ksep * Kfov * diagonal_length;

        float Depthsep = Ksep_Kfov_diagonal * (1.0 - maxC);
        float EPSILON = 1.19e-07f;
        Wdepth += clamp((Depthsep / (abs(maxC - btmLeft4) + EPSILON)), 0.0, 1.0);
        Wdepth += clamp((Depthsep / (abs(maxC - btmRight4) + EPSILON)), 0.0, 1.0);
        Wdepth += clamp((Depthsep / (abs(maxC - topLeft4) + EPSILON)), 0.0, 1.0);
        Wdepth += clamp((Depthsep / (abs(maxC - topRight4) + EPSILON)), 0.0, 1.0);
        depthclip = clamp(1.0f - Wdepth * 0.25, 0.0, 1.0);
    }

    //refer to ue/fsr2 PostProcessFFX_FSR2ConvertVelocity.usf, and using nearest depth for dilated motion

    vec4 EncodedVelocity = texelFetch(T_vel, ivec2(InputPos), 0);

    vec2 motion;
    if (EncodedVelocity.x > 0.0)
    {
        motion = decodeVelocityFromTexture(EncodedVelocity.xy);
    }
    else
    {
        vec2 ScreenPos = vec2(2.0f * v_uv.x - 1.0f, 1.0f - 2.0f * v_uv.y);
        vec3 Position = vec3(ScreenPos, btmLeftMax9);    //this_clip
        vec4 PreClip = P_clipToPrevClip[3] + ((P_clipToPrevClip[2] * Position.z) + ((P_clipToPrevClip[1] * ScreenPos.y) + (P_clipToPrevClip[0] * ScreenPos.x)));
        vec2 PreScreen = PreClip.xy / PreClip.w;
        motion = Position.xy - PreScreen;
    }
    o = vec4(motion, depthclip, 0.0);

}
)";

inline constexpr const char* kSgsr2UpscaleBody = R"(
float FastLanczos(float base)
{
    float y = base - 1.0f;
    float y2 = y * y;
    float y_temp = 0.75f * y + y2;
    return y_temp * y2;
}

void main()
{
    float Biasmax_viewportXScale = P_scaleRatio.x;
    float scalefactor = P_scaleRatio.y;

    highp vec2 Hruv = v_uv;

    highp vec2 Jitteruv;
    Jitteruv.x = clamp(Hruv.x + (P_jitterOffset.x * P_renderSizeRcp.x), 0.0, 1.0);
    Jitteruv.y = clamp(Hruv.y + (P_jitterOffset.y * P_renderSizeRcp.y), 0.0, 1.0);

    highp ivec2 InputPos = ivec2(Jitteruv * P_renderSize);

    highp vec3 mda = textureLod(T_motion, Jitteruv, 0.0).xyz;
    highp vec2 Motion = mda.xy;

    highp vec2 PrevUV;
    PrevUV.x = clamp(-0.5 * Motion.x + Hruv.x, 0.0, 1.0);
    PrevUV.y = clamp(0.5 * Motion.y + Hruv.y, 0.0, 1.0);

    float depthfactor = mda.z;

    vec3 HistoryColor = textureLod(T_prev, PrevUV, 0.0).xyz;

    /////upsample and compute box
    vec4 Upsampledcw = vec4(0.0);
    float biasmax = Biasmax_viewportXScale ;
    float biasmin = max(1.0f, 0.3 + 0.3 * biasmax);
    float biasfactor = 0.25f * depthfactor;
    float kernelbias = mix(biasmax, biasmin, biasfactor);
    float motion_viewport_len = length(Motion * P_outputSize);
    float curvebias = mix(-2.0, -3.0, clamp(motion_viewport_len * 0.02, 0.0, 1.0));

    vec3 rectboxcenter = vec3(0.0);
    vec3 rectboxvar = vec3(0.0);
    float rectboxweight = 0.0;
    highp vec2 srcpos = vec2(InputPos) + vec2(0.5) - P_jitterOffset;

    kernelbias *= 0.5f;
    float kernelbias2 = kernelbias * kernelbias;
    vec2 srcpos_srcOutputPos = srcpos - Hruv * P_renderSize;  //srcOutputPos = Hruv * P_renderSize;
    vec3 rectboxmin;
    vec3 rectboxmax;
    vec3 topMid = texelFetch(T_color, InputPos + ivec2(0, 1), 0).xyz;
    {

        vec3 samplecolor = topMid;
        vec2 baseoffset = srcpos_srcOutputPos + vec2(0.0, 1.0);
        float baseoffset_dot = dot(baseoffset, baseoffset);
        float base = clamp(baseoffset_dot * kernelbias2, 0.0f, 1.0f);
        float weight = FastLanczos(base);
        Upsampledcw += vec4(samplecolor * weight, weight);
        float boxweight = exp(baseoffset_dot * curvebias);
        rectboxmin = samplecolor;
        rectboxmax = samplecolor;
        vec3 wsample = samplecolor * boxweight;
        rectboxcenter += wsample;
        rectboxvar += (samplecolor * wsample);
        rectboxweight += boxweight;
    }
    vec3 rightMid = texelFetch(T_color, InputPos + ivec2(1, 0), 0).xyz;
    {

        vec3 samplecolor = rightMid;
        vec2 baseoffset = srcpos_srcOutputPos + vec2(1.0, 0.0);
        float baseoffset_dot = dot(baseoffset, baseoffset);
        float base = clamp(baseoffset_dot * kernelbias2, 0.0f, 1.0f);
        float weight = FastLanczos(base);
        Upsampledcw += vec4(samplecolor * weight, weight);
        float boxweight = exp(baseoffset_dot * curvebias);
        rectboxmin = min(rectboxmin, samplecolor);
        rectboxmax = max(rectboxmax, samplecolor);
        vec3 wsample = samplecolor * boxweight;
        rectboxcenter += wsample;
        rectboxvar += (samplecolor * wsample);
        rectboxweight += boxweight;
    }
    vec3 leftMid = texelFetch(T_color, InputPos + ivec2(-1, 0) , 0).xyz;
    {

        vec3 samplecolor = leftMid;
        vec2 baseoffset = srcpos_srcOutputPos + vec2(-1.0, 0.0);
        float baseoffset_dot = dot(baseoffset, baseoffset);
        float base = clamp(baseoffset_dot * kernelbias2, 0.0f, 1.0f);
        float weight = FastLanczos(base);
        Upsampledcw += vec4(samplecolor * weight, weight);
        float boxweight = exp(baseoffset_dot * curvebias);
        rectboxmin = min(rectboxmin, samplecolor);
        rectboxmax = max(rectboxmax, samplecolor);
        vec3 wsample = samplecolor * boxweight;
        rectboxcenter += wsample;
        rectboxvar += (samplecolor * wsample);
        rectboxweight += boxweight;
    }
    vec3 centerMid = texelFetch(T_color, InputPos + ivec2(0, 0) , 0).xyz;
    {

        vec3 samplecolor = centerMid;
        vec2 baseoffset = srcpos_srcOutputPos;
        float baseoffset_dot = dot(baseoffset, baseoffset);
        float base = clamp(baseoffset_dot * kernelbias2, 0.0f, 1.0f);
        float weight = FastLanczos(base);
        Upsampledcw += vec4(samplecolor * weight, weight);
        float boxweight = exp(baseoffset_dot * curvebias);
        rectboxmin = min(rectboxmin, samplecolor);
        rectboxmax = max(rectboxmax, samplecolor);
        vec3 wsample = samplecolor * boxweight;
        rectboxcenter += wsample;
        rectboxvar += (samplecolor * wsample);
        rectboxweight += boxweight;
    }
    vec3 btmMid = texelFetch(T_color, InputPos + ivec2(0, -1) , 0).xyz;
    {

        vec3 samplecolor = btmMid;
        vec2 baseoffset = srcpos_srcOutputPos + vec2(0.0, -1.0);
        float baseoffset_dot = dot(baseoffset, baseoffset);
        float base = clamp(baseoffset_dot * kernelbias2, 0.0f, 1.0f);
        float weight = FastLanczos(base);
        Upsampledcw += vec4(samplecolor * weight, weight);
        float boxweight = exp(baseoffset_dot * curvebias);
        rectboxmin = min(rectboxmin, samplecolor);
        rectboxmax = max(rectboxmax, samplecolor);
        vec3 wsample = samplecolor * boxweight;
        rectboxcenter += wsample;
        rectboxvar += (samplecolor * wsample);
        rectboxweight += boxweight;
    }

    //if (P_sameCameraFrmNum!=0u)  //maybe disable this for ultra performance
    if (false)  //maybe disable this for ultra performance, true could generate more realistic output
    {
        {
            vec3 topRight = texelFetch(T_color, InputPos + ivec2(1, 1), 0).xyz;
            vec3 samplecolor = topRight;
            vec2 baseoffset = srcpos_srcOutputPos + vec2(1.0, 1.0);
            float baseoffset_dot = dot(baseoffset, baseoffset);
            float base = clamp(baseoffset_dot * kernelbias2, 0.0, 1.0);
            float weight = FastLanczos(base);
            Upsampledcw += vec4(samplecolor * weight, weight);
            float boxweight = exp(baseoffset_dot * curvebias);
            rectboxmin = min(rectboxmin, samplecolor);
            rectboxmax = max(rectboxmax, samplecolor);
            vec3 wsample = samplecolor * boxweight;
            rectboxcenter += wsample;
            rectboxvar += (samplecolor * wsample);
            rectboxweight += boxweight;
        }
        {
            vec3 topLeft = texelFetch(T_color, InputPos + ivec2(-1, 1), 0).xyz;
            vec3 samplecolor = topLeft;
            vec2 baseoffset = srcpos_srcOutputPos + vec2(-1.0, 1.0);
            float baseoffset_dot = dot(baseoffset, baseoffset);
            float base = clamp(baseoffset_dot * kernelbias2, 0.0f, 1.0f);
            float weight = FastLanczos(base);
            Upsampledcw += vec4(samplecolor * weight, weight);
            float boxweight = exp(baseoffset_dot * curvebias);
            rectboxmin = min(rectboxmin, samplecolor);
            rectboxmax = max(rectboxmax, samplecolor);
            vec3 wsample = samplecolor * boxweight;
            rectboxcenter += wsample;
            rectboxvar += (samplecolor * wsample);
            rectboxweight += boxweight;
        }
        {
            vec3 btmRight = texelFetch(T_color, InputPos + ivec2(1, -1) , 0).xyz;
            vec3 samplecolor = btmRight;
            vec2 baseoffset = srcpos_srcOutputPos + vec2(1.0, -1.0);
            float baseoffset_dot = dot(baseoffset, baseoffset);
            float base = clamp(baseoffset_dot * kernelbias2, 0.0f, 1.0f);
            float weight = FastLanczos(base);
            Upsampledcw += vec4(samplecolor * weight, weight);
            float boxweight = exp(baseoffset_dot * curvebias);
            rectboxmin = min(rectboxmin, samplecolor);
            rectboxmax = max(rectboxmax, samplecolor);
            vec3 wsample = samplecolor * boxweight;
            rectboxcenter += wsample;
            rectboxvar += (samplecolor * wsample);
            rectboxweight += boxweight;
        }

        {
            vec3 btmLeft = texelFetch(T_color, InputPos + ivec2(-1, -1) , 0).xyz;
            vec3 samplecolor = btmLeft;
            vec2 baseoffset = srcpos_srcOutputPos + vec2(-1.0, -1.0);
            float baseoffset_dot = dot(baseoffset, baseoffset);
            float base = clamp(baseoffset_dot * kernelbias2, 0.0f, 1.0f);
            float weight = FastLanczos(base);
            Upsampledcw += vec4(samplecolor * weight, weight);
            float boxweight = exp(baseoffset_dot * curvebias);
            rectboxmin = min(rectboxmin, samplecolor);
            rectboxmax = max(rectboxmax, samplecolor);
            vec3 wsample = samplecolor * boxweight;
            rectboxcenter += wsample;
            rectboxvar += (samplecolor * wsample);
            rectboxweight += boxweight;
        }
    }

    rectboxweight = 1.0 / rectboxweight;
    rectboxcenter *= rectboxweight;
    rectboxvar *= rectboxweight;
    rectboxvar = sqrt(abs(rectboxvar - rectboxcenter * rectboxcenter));

    Upsampledcw.xyz =  clamp(Upsampledcw.xyz / Upsampledcw.w, rectboxmin-vec3(0.075), rectboxmax+vec3(0.075));
    Upsampledcw.w = Upsampledcw.w * (1.0f / 3.0f) ;

    float baseupdate = 1.0f - depthfactor;
    baseupdate = min(baseupdate, mix(baseupdate, Upsampledcw.w *10.0f, clamp(10.0f* motion_viewport_len, 0.0, 1.0)));
    baseupdate = min(baseupdate, mix(baseupdate, Upsampledcw.w, clamp(motion_viewport_len *0.05f, 0.0, 1.0)));
    float basealpha = baseupdate;

    const float EPSILON = 1.192e-07f;
    float boxscale = max(depthfactor, clamp(motion_viewport_len * 0.05f, 0.0, 1.0));
    float boxsize = mix(scalefactor, 1.0f, boxscale);
    vec3 sboxvar = rectboxvar * boxsize;
    vec3 boxmin = rectboxcenter - sboxvar;
    vec3 boxmax = rectboxcenter + sboxvar;
    rectboxmax = min(rectboxmax, boxmax);
    rectboxmin = max(rectboxmin, boxmin);

    vec3 clampedcolor = clamp(HistoryColor, rectboxmin, rectboxmax);
    float startLerpValue = P_minLerpContribution;
    if ((abs(mda.x) + abs(mda.y)) > 0.000001) startLerpValue = 0.0;
    float lerpcontribution = (any(greaterThan(rectboxmin, HistoryColor)) || any(greaterThan(HistoryColor, rectboxmax))) ? startLerpValue : 1.0f;

    HistoryColor = mix(clampedcolor, HistoryColor, clamp(lerpcontribution, 0.0, 1.0));
    float basemin = min(basealpha, 0.1f);
    basealpha = mix(basemin, basealpha, clamp(lerpcontribution, 0.0, 1.0));

    ////blend color
    float alphasum = max(EPSILON, basealpha + Upsampledcw.w);
    float alpha = clamp(Upsampledcw.w / alphasum + P_reset, 0.0, 1.0);

    Upsampledcw.xyz = mix(HistoryColor, Upsampledcw.xyz, alpha);

    o = vec4(Upsampledcw.xyz, 0.0);
}
)";

// Complete SGSR2 fragment shader for `pass` on GLES (vulkan=false:
// default-block uniforms, explicit binding numbers) or Vulkan (vulkan=true:
// set-1 samplers; the parameters live in the push-constant block the vertex
// stage's u_dst/u_src occupy bytes 0..31 of, so SGSR2 params start at 32).
// Convert totals 116 push bytes, upscale 80 (aux layout budgets 128).
inline std::string sgsr2_fragment(Sgsr2Pass pass, bool vulkan) {
    const bool convert = pass == Sgsr2Pass::Convert;
    std::string s = "#version 320 es\n";
    s += "precision mediump float;\n";
    s += "precision highp int;\n";
    if (vulkan) {
        if (convert) {
            s += "layout(set = 1, binding = 0) uniform mediump sampler2D T_depth;\n";
            s += "layout(set = 1, binding = 1) uniform mediump sampler2D T_vel;\n";
        } else {
            s += "layout(set = 1, binding = 0) uniform mediump sampler2D T_prev;\n";
            s += "layout(set = 1, binding = 1) uniform mediump sampler2D T_motion;\n";
            s += "layout(set = 1, binding = 2) uniform mediump sampler2D T_color;\n";
        }
        s += "layout(push_constant) uniform Pc {\n";
        s += " layout(offset = 0) vec4 u_dst;\n";
        s += " layout(offset = 16) vec4 u_src;\n";
        if (convert) {
            s += " layout(offset = 32) vec4 p_clipToPrevClip[4];\n";
            s += " layout(offset = 96) vec2 p_renderSize;\n";
            s += " layout(offset = 104) vec2 p_renderSizeRcp;\n";
            s += " layout(offset = 112) float p_cameraFovAngleHor;\n";
            s += "} pc;\n";
            s += "#define P_clipToPrevClip pc.p_clipToPrevClip\n";
            s += "#define P_renderSize pc.p_renderSize\n";
            s += "#define P_renderSizeRcp pc.p_renderSizeRcp\n";
            s += "#define P_cameraFovAngleHor pc.p_cameraFovAngleHor\n";
        } else {
            s += " layout(offset = 32) vec2 p_renderSize;\n";
            s += " layout(offset = 40) vec2 p_renderSizeRcp;\n";
            s += " layout(offset = 48) vec2 p_outputSize;\n";
            s += " layout(offset = 56) vec2 p_jitterOffset;\n";
            s += " layout(offset = 64) vec2 p_scaleRatio;\n";
            s += " layout(offset = 72) float p_minLerpContribution;\n";
            s += " layout(offset = 76) float p_reset;\n";
            s += "} pc;\n";
            s += "#define P_renderSize pc.p_renderSize\n";
            s += "#define P_renderSizeRcp pc.p_renderSizeRcp\n";
            s += "#define P_outputSize pc.p_outputSize\n";
            s += "#define P_jitterOffset pc.p_jitterOffset\n";
            s += "#define P_scaleRatio pc.p_scaleRatio\n";
            s += "#define P_minLerpContribution pc.p_minLerpContribution\n";
            s += "#define P_reset pc.p_reset\n";
        }
        s += "layout(location = 0) in highp vec2 v_uv;\n";
    } else {
        if (convert) {
            s += "layout(binding = 0) uniform mediump sampler2D T_depth;\n";
            s += "layout(binding = 1) uniform mediump sampler2D T_vel;\n";
        } else {
            s += "layout(binding = 0) uniform mediump sampler2D T_prev;\n";
            s += "layout(binding = 1) uniform mediump sampler2D T_motion;\n";
            s += "layout(binding = 2) uniform mediump sampler2D T_color;\n";
        }
        if (convert) {
            s += "uniform highp vec4 P_clipToPrevClip[4];\n";
            s += "uniform highp vec2 P_renderSize;\n";
            s += "uniform highp vec2 P_renderSizeRcp;\n";
            s += "uniform highp float P_cameraFovAngleHor;\n";
        } else {
            s += "uniform highp vec2 P_renderSize;\n";
            s += "uniform highp vec2 P_renderSizeRcp;\n";
            s += "uniform highp vec2 P_outputSize;\n";
            s += "uniform highp vec2 P_jitterOffset;\n";
            s += "uniform highp vec2 P_scaleRatio;\n";
            s += "uniform highp float P_minLerpContribution;\n";
            s += "uniform highp float P_reset;\n";
        }
        s += "in highp vec2 v_uv;\n";
    }
    s += "layout(location = 0) out vec4 o;\n";
    s += convert ? kSgsr2ConvertBody : kSgsr2UpscaleBody;
    return s;
}

}  // namespace ma::gfx::upscale_glsl
