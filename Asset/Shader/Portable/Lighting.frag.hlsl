// =======================================================================
// Deferred Lighting (Portable)。
// D3D11 版 Source/Shader/Material/*Shader.hlsli と MaterialFunc.hlsli の
// Directional Light 1 灯分を移植したもの。差分:
//   - CSM 3 Cascade ではなく 1 枚の Directional Shadow Map (PCF 5x5)
//   - Point / Spot / Clustered Light、Lighting Debug Flag は未対応
// =======================================================================
#include "PortableCommon.hlsli"

GE_FRAGMENT_TEXTURE(GAlbedo, 0);
GE_FRAGMENT_TEXTURE(GNormal, 1);
GE_FRAGMENT_TEXTURE(GPosition, 2);
GE_FRAGMENT_TEXTURE(GMaterial, 3);
GE_FRAGMENT_TEXTURE(GEmissive, 4);
GE_FRAGMENT_TEXTURE(ShadowMap, 5);
GE_FRAGMENT_TEXTURE(EnvironmentMap, 6);

GE_FRAGMENT_UNIFORMS(LightingPS, 0)
{
	float4 CameraPosition;
	float4 LightDirection;   // xyz = 光の進行方向, w = 1 なら Directional Light あり
	float4 LightColor;       // rgb = Diffuse, w = CastShadow
	float4 LightAmbient;     // rgb
	row_major float4x4 LightViewProjection;
	float4 ShadowParams;     // x = 1 / ShadowMapSize, y = Depth Bias, z = Normal Offset, w = EnvironmentMap 有効
	float4 ClearColor;
};

struct PSInput
{
	float4 Position : SV_Position;
	GE_VK_LOCATION(0) float2 TexCoord : TEXCOORD0;
};

struct LightingResult
{
	float3 diffuse;
	float3 specular;
	float3 ambient;
};

// ---------------------------------------------------------------- BRDF (MaterialFunc.hlsli)
float3 FresnelSchlick(float cosTheta, float3 F0)
{
	return F0 + (1.0f - F0) * pow(1.0f - cosTheta, 5.0f);
}

float SchlickGGX(float NdotV, float roughness)
{
	const float k = (roughness * roughness + 1.0f) / 8.0f;
	return NdotV / (NdotV * (1.0f - k) + k);
}

float G_Smith(float3 N, float3 V, float3 L, float roughness)
{
	return SchlickGGX(saturate(dot(N, V)), roughness) * SchlickGGX(saturate(dot(N, L)), roughness);
}

float D_GTR2(float NdotH, float roughness)
{
	const float a = roughness * roughness;
	const float a2 = a * a;
	const float d = (NdotH * NdotH) * (a2 - 1.0f) + 1.0f;
	return a2 / (PI * d * d);
}

float3 FresnelSchlickRoughness(float cosTheta, float3 F0, float roughness)
{
	return F0 + (max((float3)(1.0f - roughness), F0) - F0) * pow(1.0f - cosTheta, 5.0f);
}

float Quantize4(float v)
{
	v = saturate(v);
	v = floor(v * 4.0f) / 3.0f;
	return saturate(saturate(saturate(v - 0.1f) + 0.2f) - 0.1f);
}

// ---------------------------------------------------------------- Shadow
float ShadowFactor(float3 worldPos, float3 N, float NdotL)
{
	if (LightColor.w < 0.5f)
	{
		return 1.0f;
	}
	const float3 offsetPos = worldPos + N * ShadowParams.z * (1.0f - 0.5f * NdotL);
	const float4 clip = mul(float4(offsetPos, 1.0f), LightViewProjection);
	const float3 ndc = clip.xyz / clip.w;
	const float2 uv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
	if (any(uv < 0.0f) || any(uv > 1.0f) || ndc.z > 1.0f)
	{
		return 1.0f;
	}
	// PCF 5x5 は ±2 texel 離れた点の深度と比べるので、受光面の傾き (tan θ) × 2.5 texel 分の Bias が要る。
	const float tanTheta = min(sqrt(saturate(1.0f - NdotL * NdotL)) / max(NdotL, 0.05f), 5.0f);
	const float depth = ndc.z - ShadowParams.y * (1.0f + 2.5f * tanTheta);
	float lit = 0.0f;
	[unroll]
	for (int y = -2; y <= 2; ++y)
	{
		[unroll]
		for (int x = -2; x <= 2; ++x)
		{
			const float stored = ShadowMap.SampleLevel(ShadowMapSampler, uv + float2(x, y) * ShadowParams.x, 0.0f).r;
			lit += depth <= stored ? 1.0f : 0.0f;
		}
	}
	return lit / 25.0f;
}

LightingResult ComputeLighting(float3 worldPos, float3 N, float3 V, float metallic, float roughness)
{
	LightingResult result = (LightingResult)0;
	if (LightDirection.w < 0.5f)
	{
		return result;
	}
	result.ambient = LightAmbient.rgb;
	const float3 L = normalize(-LightDirection.xyz);
	const float NdotL = saturate(dot(N, L));
	if (NdotL <= 0.0f)
	{
		return result;
	}
	const float shadow = ShadowFactor(worldPos, N, NdotL);
	const float3 F0 = lerp(float3(0.04f, 0.04f, 0.04f), float3(1.0f, 1.0f, 1.0f), metallic);

	// AccumulatePunctualLight
	const float NdotV = saturate(dot(N, V));
	const float toonShadow = lerp(0.1f, 1.0f, shadow);
	const float3 diffuse = LightColor.rgb * NdotL * toonShadow;
	const float3 H = normalize(V + L);
	const float NdotH = saturate(dot(N, H));
	const float3 F = FresnelSchlick(saturate(dot(V, H)), F0);
	const float G = G_Smith(N, V, L, roughness);
	const float D = D_GTR2(NdotH, roughness);
	const float3 specBRDF = (D * G * F) / max(4.0f * NdotL * NdotV, 0.001f);
	const float specularShadow = lerp(1.0f, shadow, saturate(1.0f - roughness));
	result.diffuse = saturate(diffuse);
	result.specular = specBRDF * LightColor.rgb * NdotL * specularShadow;
	return result;
}

// ---------------------------------------------------------------- Materials
float2 DirToSkyUV(float3 dir)
{
	const float phi = atan2(dir.x, dir.z);
	const float theta = asin(clamp(dir.y, -1.0f, 1.0f));
	return float2(phi * 0.1591549f + 0.5f, 0.5f - theta * 0.3183098f);
}

float GetNoiseFromWorldPos(float3 worldPos)
{
	const float2 seed = worldPos.xy + worldPos.z;
	return frac(52.9829189f * frac(dot(seed, float2(0.06711056f, 0.00583715f))));
}

float3 ShadePBR(float3 baseColor, float3 worldPos, float3 N, float3 V, float metallic, float roughness, bool useEnvironment)
{
	const float dotNV = saturate(dot(N, V));
	const float3 F0 = baseColor * metallic;
	const LightingResult lighting = ComputeLighting(worldPos, N, V, metallic, roughness);
	const float3 F = FresnelSchlickRoughness(dotNV, F0, roughness);
	float3 envSpecular = 0.0f;
	if (useEnvironment && ShadowParams.w > 0.5f && metallic > 0.0f)
	{
		const float3 R = reflect(-V, N);
		const float3 up = abs(R.y) < 0.999f ? float3(0, 1, 0) : float3(1, 0, 0);
		const float3 T = normalize(cross(up, R));
		const float3 B = cross(R, T);
		const float spread = roughness * roughness;
		float s, c;
		sincos(GetNoiseFromWorldPos(worldPos) * 2.0f * PI, s, c);
		float3 accum = 0.0f;
		[unroll]
		for (int i = 0; i < 8; ++i)
		{
			const float r = sqrt(i + 0.5f) * 0.35355339f;
			const float theta = i * 2.3999632f;
			const float2 p = float2(cos(theta), sin(theta)) * r * spread;
			const float2 rotated = float2(p.x * c - p.y * s, p.x * s + p.y * c);
			const float3 sampleDir = normalize(R + T * rotated.x + B * rotated.y);
			accum += EnvironmentMap.SampleLevel(EnvironmentMapSampler, DirToSkyUV(sampleDir), 0.0f).rgb;
		}
		envSpecular = accum * 0.125f * F;
	}
	const float3 diffuse = saturate(lighting.diffuse) * baseColor;
	const float3 ambient = lighting.ambient * baseColor * (1.0f - metallic);
	return saturate(diffuse + ambient + lighting.specular + envSpecular);
}

float HalftoneDot(float2 pixel, float diffIntensity)
{
	const float c = 0.7071f;
	const float s = 0.7071f;
	const float2x2 rotMat = float2x2(c, -s, s, c);
	float2 pixelPos = mul(pixel, rotMat) / 5.0f;
	const float rowIndex = floor(pixelPos.y);
	pixelPos.x += frac(rowIndex * 0.5f) > 0.0f ? 0.5f : 0.0f;
	const float dist = length(frac(pixelPos) - 0.5f);
	const float dotRadius = smoothstep(0.0f, 1.5f, diffIntensity) * 0.9f;
	return 1.0f - smoothstep(dotRadius - 0.05f, dotRadius + 0.05f, dist);
}

// ToonShader.hlsli (rim == false) / RimToonShader.hlsli (rim == true)
float3 ShadeToon(float3 baseColor, float3 worldPos, float3 N, float3 V, float metallic, float roughness, float2 pixel, bool rim)
{
	const LightingResult lighting = ComputeLighting(worldPos, N, V, metallic, roughness);
	const float diffIntensity = length(lighting.diffuse);
	const float diffStep = Quantize4(diffIntensity);
	const float lightDot = HalftoneDot(pixel, diffIntensity);
	const float3 shadowBase = pow(baseColor, 1.5f) * float3(0.9f, 0.9f, 1.1f);
	const float3 shadowColor = lerp(baseColor * 0.5f, shadowBase, 0.7f);
	const float lightFactor = rim ? lightDot * diffStep : saturate(0.3f + lightDot * diffStep);
	const float3 surfaceColor = lerp(shadowColor, baseColor, lightFactor);
	const float specIntensity = length(lighting.specular);
	const float toonSpec = smoothstep(0.45f, 0.55f, specIntensity);
	const float3 finalSpecular = lighting.specular * toonSpec * (baseColor + 0.5f);
	const float rimTerm = 1.0f - saturate(dot(N, V));
	const float rimLogic = smoothstep(0.1f, 0.15f, pow(rimTerm, 3.0f));
	const float3 rimColor = saturate(baseColor + 0.1f) * 3.0f * rimLogic;
	const float3 minAmbient = max(lighting.ambient, float3(0.4f, 0.4f, 0.4f));
	float3 color = (minAmbient + 0.5f * lightDot) * surfaceColor + finalSpecular;
	if (rim)
	{
		color += rimColor;
	}
	return saturate(color);
}

// PBRToonShader.hlsli
float3 ShadePBRToon(float3 baseColor, float3 worldPos, float3 N, float3 V, float metallic, float roughness, float3 emissive)
{
	const LightingResult lighting = ComputeLighting(worldPos, N, V, metallic, roughness);
	const float diffIntensity = length(lighting.diffuse);
	float toonDiff = 0.15f;
	toonDiff += smoothstep(0.20f, 0.22f, diffIntensity) * 0.35f;
	toonDiff += smoothstep(0.55f, 0.57f, diffIntensity) * 0.50f;
	const float toonSpec = smoothstep(0.48f, 0.52f, length(lighting.specular));
	const float3 shadowColor = baseColor * float3(0.6f, 0.6f, 0.8f);
	const float3 surfaceColor = lerp(shadowColor, baseColor, toonDiff);
	return saturate((lighting.diffuse * toonDiff + lighting.ambient) * surfaceColor + lighting.specular * toonSpec + emissive);
}

float4 main(PSInput input) : SV_Target0
{
	const float4 position = GPosition.SampleLevel(GPositionSampler, input.TexCoord, 0.0f);
	if (position.w < 0.5f)
	{
		return ClearColor;
	}
	const float4 albedo = GAlbedo.SampleLevel(GAlbedoSampler, input.TexCoord, 0.0f);
	const float3 N = normalize(GNormal.SampleLevel(GNormalSampler, input.TexCoord, 0.0f).xyz);
	const float4 material = GMaterial.SampleLevel(GMaterialSampler, input.TexCoord, 0.0f);
	const float4 emissiveSample = GEmissive.SampleLevel(GEmissiveSampler, input.TexCoord, 0.0f);
	const float3 emissive = emissiveSample.rgb * emissiveSample.a;
	const float3 V = normalize(CameraPosition.xyz - position.xyz);
	const float metallic = saturate(material.x);
	const float roughness = saturate(material.y);
	const int shaderId = (int)round(material.z);
	const bool useEnvironment = material.w > 0.5f;

	float3 color;
	switch (shaderId)
	{
	case SHADER_PBR:
		color = ShadePBR(albedo.rgb, position.xyz, N, V, metallic, roughness, useEnvironment);
		break;
	case SHADER_PBR_TOON:
		color = ShadePBRToon(albedo.rgb, position.xyz, N, V, metallic, roughness, emissive);
		break;
	case SHADER_TOON:
		color = ShadeToon(albedo.rgb, position.xyz, N, V, metallic, roughness, input.Position.xy, false);
		break;
	case SHADER_RIM_TOON:
		color = ShadeToon(albedo.rgb, position.xyz, N, V, metallic, roughness, input.Position.xy, true);
		break;
	default:
		color = albedo.rgb;
		break;
	}
	return float4(color + emissive, 1.0f);
}
