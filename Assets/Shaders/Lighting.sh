#ifndef __LIGHTING_SH__
#define __LIGHTING_SH__
#include "SolarEclipse.sh"
// Physically based shading: GGX / Smith-GGX correlated / Schlick, Lambert diffuse.
// Directional lights come from uniforms; local lights from clustered light lists.

#define PI 3.14159265359
#define MAX_DIRECTIONAL_LIGHTS 4
#define LIGHT_DATA_WIDTH 2048.0      // 8 texels per light, 256 lights
#define LIGHT_DATA_TEXELS 8.0
#define CLUSTER_INDEX_WIDTH 1024.0
#define CLUSTER_INDEX_HEIGHT 128.0
#define MAX_LIGHTS_PER_CLUSTER 64

uniform vec4 u_lightParams;                              // x directional count, y local light count, z ambient intensity, w IBL enabled
uniform vec4 u_dirLightDirection[MAX_DIRECTIONAL_LIGHTS]; // xyz direction light travels, w shadowed (1)
uniform vec4 u_dirLightColor[MAX_DIRECTIONAL_LIGHTS];     // rgb linear colour * intensity, w 1 = sky sun (eclipsed, shaded by the sky's clouds)
uniform vec4 u_cloudShadow;                              // xy the world x, z the sun's cloud shadow map is centred on, z 1 / its width in metres (0: none), w the world height it was made for
uniform vec4 u_clusterParams;                            // x tile width px, y tile height px, z slice scale, w slice bias
uniform vec4 u_clusterGrid;                              // x, y, z grid size, w 1 = gl_FragCoord origin bottom-left
uniform vec4 u_ambientSky;                               // rgb sky ambient (linear)
uniform vec4 u_ambientGround;                            // rgb ground ambient (linear)

SAMPLER2D(s_lightData, 8);
SAMPLER2D(s_clusterGrid, 9);
SAMPLER2D(s_clusterIndices, 10);
SAMPLER2DSHADOW(s_shadowMap, 11);
SAMPLER2DSHADOW(s_spotShadowMap, 12);
SAMPLERCUBE(s_envSpecular, 13);
SAMPLERCUBE(s_envIrradiance, 14);
SAMPLER2D(s_brdfLut, 15);    // rg the environment BRDF (scale, bias); b the sun's cloud shadow map (Sky/CloudShadow.frag)

// How much of the sky sun's light the sky's clouds let through to a point: the cloud shadow map
// holds it for a level sheet at one height, so a point above or below reads where the sun's ray
// through it crosses that sheet. 1 outside the map, into which it fades.
float directionalCloudShadow(int _index, vec3 _position)
{
	if (u_cloudShadow.z <= 0.0)
	{
		return 1.0;
	}
	vec3 toSun = -u_dirLightDirection[_index].xyz;
	vec2 xz = _position.xz + toSun.xz * ((u_cloudShadow.w - _position.y) / max(toSun.y, 0.05));
	vec2 uv = (xz - u_cloudShadow.xy) * u_cloudShadow.z + 0.5;
	vec2 edge = saturate((0.5 - abs(uv - 0.5)) * 10.0);
	return mix(1.0, texture2DLod(s_brdfLut, uv, 0.0).b, edge.x * edge.y);
}

// What reaches a point of a directional light that is the sky's sun: less under the moon in an
// eclipse, and under the sky's clouds.
float directionalEclipse(int _index, vec3 _position)
{
	return u_dirLightColor[_index].w > 0.5 ? solarVisibility(_position) * directionalCloudShadow(_index, _position) : 1.0;
}

vec3 directionalRadiance(int _index, vec3 _position)
{
	return u_dirLightColor[_index].rgb * directionalEclipse(_index, _position);
}

uniform vec4 u_envParams;            // x intensity, y specular mip count - 1, z 1 = environment ready

// Shadows. Both maps are 2x2 atlases; the matrices map world space straight to atlas uv + depth.
uniform mat4 u_shadowMatrix[4];      // sun cascades
uniform vec4 u_cascadeSplits;        // view depth where each cascade ends
uniform vec4 u_cascadeTexel;         // world size of one shadow texel, per cascade
uniform vec4 u_shadowParams;         // x depth bias, y normal bias (texels), z 1 / atlas size, w 0 off, 1 on, 2 tint cascades
uniform mat4 u_localShadowMatrix[16];   // 0-3 spot lights, 4-15 point light cube faces (light * 6 + face)
uniform vec4 u_spotShadowParams;        // local shadow atlas: xy 1 / size, zw spot tile size (uv)
uniform vec4 u_pointShadowParams;       // x u where point tiles start, yz point tile size (uv)

#if BGFX_SHADER_LANGUAGE_GLSL >= 130
#	define shadowCompare(_sampler, _coord) texture(_sampler, _coord)
#	define cubeLod(_sampler, _dir, _lod) textureLod(_sampler, _dir, _lod)
#else
#	define shadowCompare(_sampler, _coord) shadow2D(_sampler, _coord)
#	define cubeLod(_sampler, _dir, _lod) textureCubeLod(_sampler, _dir, _lod)
#endif

float D_GGX(float _NoH, float _a)
{
	float a2 = _a * _a;
	float f = (_NoH * a2 - _NoH) * _NoH + 1.0;
	return a2 / (PI * f * f + 1e-7);
}

float V_SmithGGXCorrelated(float _NoV, float _NoL, float _a)
{
	float a2 = _a * _a;
	float ggxL = _NoV * sqrt((-_NoL * a2 + _NoL) * _NoL + a2);
	float ggxV = _NoL * sqrt((-_NoV * a2 + _NoV) * _NoV + a2);
	return 0.5 / (ggxV + ggxL + 1e-7);
}

vec3 F_Schlick(float _VoH, vec3 _f0)
{
	float f = pow(1.0 - _VoH, 5.0);
	return f + _f0 * (1.0 - f);
}

struct Surface
{
	vec3 position;
	vec3 normal;
	vec3 view;
	vec3 diffuseColor;
	vec3 f0;
	float roughness;   // perceptual
	float NoV;
};

// Radiance arriving from direction _L (towards the light) with colour _radiance.
vec3 shadeLight(Surface _s, vec3 _L, vec3 _radiance)
{
	float NoL = clamp(dot(_s.normal, _L), 0.0, 1.0);
	if (NoL <= 0.0)
	{
		return vec3_splat(0.0);
	}
	vec3 H = normalize(_L + _s.view);
	float NoH = clamp(dot(_s.normal, H), 0.0, 1.0);
	float VoH = clamp(dot(_s.view, H), 0.0, 1.0);
	float a = _s.roughness * _s.roughness;
	float D = D_GGX(NoH, a);
	float V = V_SmithGGXCorrelated(_s.NoV, NoL, a);
	vec3 F = F_Schlick(VoH, _s.f0);
	vec3 specular = D * V * F;
	vec3 diffuse = _s.diffuseColor * (1.0 / PI);
	return (diffuse * (vec3_splat(1.0) - F) + specular) * _radiance * NoL;
}

// Windowed inverse-square falloff (smoothly reaches zero at the range). _nearField (m^2) keeps
// extended emitters finite on their surface (LightCommand::GetNearFieldArea); 0 for points.
float distanceAttenuation(float _distanceSq, float _range, float _nearField)
{
	float ratio = _distanceSq / (_range * _range);
	float window = clamp(1.0 - ratio * ratio, 0.0, 1.0);
	return window * window / max(_distanceSq + _nearField, 0.0001);
}

vec4 fetchLightTexel(float _light, float _texel)
{
	return texture2DLod(s_lightData, vec2((_light * LIGHT_DATA_TEXELS + _texel + 0.5) / LIGHT_DATA_WIDTH, 0.5), 0.0);
}

// How strongly a local light shows in volumetric fog (Light::VolumetricMultiplier, ME-409); 0 means
// the fog leaves it out.
float localLightFogScale(float _light)
{
	return fetchLightTexel(_light, 3.0).w;
}

// One-hot select of a vec4 component by a float index (0..3).
float vec4Component(vec4 _v, float _index)
{
	vec4 lower = step(vec4(0.0, 1.0, 2.0, 3.0) - 0.5, vec4_splat(_index));
	vec4 upper = step(vec4(1.0, 2.0, 3.0, 4.0) - 0.5, vec4_splat(_index));
	return dot(_v, lower - upper);
}

// Atlas tile (2x2) as minU, minV, maxU, maxV; tile 0 is the top-left of the render target.
vec4 shadowTileRect(float _tile)
{
	float column = mod(_tile, 2.0);
	float row = floor(_tile / 2.0);
	float minV = (u_clusterGrid.w > 0.5) ? (0.5 - row * 0.5) : (row * 0.5);
	return vec4(column * 0.5, minV, column * 0.5 + 0.5, minV + 0.5);
}

// 3x3 hardware-compared taps (each bilinear), kept inside the tile.
float sunShadowPcf(vec3 _coord, vec4 _rect)
{
	float texel = u_shadowParams.z;
	vec2 lo = _rect.xy + texel * 1.5;
	vec2 hi = _rect.zw - texel * 1.5;
	if (any(lessThan(_coord.xy, lo)) || any(greaterThan(_coord.xy, hi)) || _coord.z >= 1.0)
	{
		return 1.0;
	}
	float sum = 0.0;
	for (int y = -1; y <= 1; ++y)
	{
		for (int x = -1; x <= 1; ++x)
		{
			sum += shadowCompare(s_shadowMap, vec3(_coord.xy + vec2(float(x), float(y)) * texel, _coord.z));
		}
	}
	return sum / 9.0;
}

// Receiver offset that keeps a sloped surface out of its own shadow: a PCF tap t texels away sees
// the surface t*tan(theta) deeper, while lifting the point n along its normal brings it n/cos(theta)
// closer to the light, so the normal offset needs to grow with sin(theta).
vec3 shadowReceiverOffset(Surface _s, vec3 _L, float _texelWorld, float _depthBias, float _normalBias)
{
	float NoL = clamp(dot(_s.normal, _L), 0.0, 1.0);
	float sinTheta = sqrt(1.0 - NoL * NoL);
	return _s.normal * (_normalBias * _texelWorld * sinTheta) + _L * (_depthBias * _texelWorld);
}

float sunShadowCascade(Surface _s, vec3 _L, float _cascade)
{
	float texelWorld = vec4Component(u_cascadeTexel, _cascade);
	vec3 position = _s.position + shadowReceiverOffset(_s, _L, texelWorld, u_shadowParams.x, u_shadowParams.y);
	vec4 coord = mul(u_shadowMatrix[int(_cascade)], vec4(position, 1.0));
	return sunShadowPcf(coord.xyz, shadowTileRect(_cascade));
}

float sunCascadeIndex(float _viewZ)
{
	return dot(step(u_cascadeSplits, vec4_splat(_viewZ)), vec4_splat(1.0));
}

// Visibility of the shadowed directional light (index 0); _L points towards the light.
float sunShadow(Surface _s, vec3 _L, float _viewZ)
{
	float cascade = sunCascadeIndex(_viewZ);
	if (u_shadowParams.w < 0.5 || cascade > 3.5)
	{
		return 1.0;
	}
	float shadow = sunShadowCascade(_s, _L, cascade);

	// Blend into the next cascade over the last 10% of this one (and fade out after the last).
	float splitEnd = vec4Component(u_cascadeSplits, cascade);
	float splitStart = cascade > 0.5 ? vec4Component(u_cascadeSplits, cascade - 1.0) : 0.0;
	float band = (splitEnd - splitStart) * 0.1;
	float t = clamp((_viewZ - (splitEnd - band)) / max(band, 1e-4), 0.0, 1.0);
	if (t > 0.0)
	{
		float next = cascade < 2.5 ? sunShadowCascade(_s, _L, cascade + 1.0) : 1.0;
		shadow = mix(shadow, next, t);
	}
	return shadow;
}

vec3 cascadeDebugTint(float _viewZ)
{
	float cascade = sunCascadeIndex(_viewZ);
	if (u_shadowParams.w < 1.5 || cascade > 3.5)
	{
		return vec3_splat(1.0);
	}
	vec3 tints[4];
	tints[0] = vec3(1.0, 0.45, 0.45);
	tints[1] = vec3(0.45, 1.0, 0.45);
	tints[2] = vec3(0.45, 0.6, 1.0);
	tints[3] = vec3(1.0, 1.0, 0.4);
	return tints[int(cascade)];
}

// Local shadow atlas: spot tiles (0-3) in a 2x2 block on the left, point light faces (4-19) in a
// 4x4 block of smaller tiles to its right.
vec4 localShadowRect(float _tile)
{
	vec2 origin;
	vec2 size;
	if (_tile < 3.5)
	{
		size = u_spotShadowParams.zw;
		origin = vec2(mod(_tile, 2.0), floor(_tile / 2.0)) * size;
	}
	else
	{
		float t = _tile - 4.0;
		size = u_pointShadowParams.yz;
		origin = vec2(u_pointShadowParams.x, 0.0) + vec2(mod(t, 4.0), floor(t / 4.0)) * size;
	}
	float minV = (u_clusterGrid.w > 0.5) ? (1.0 - origin.y - size.y) : origin.y;
	return vec4(origin.x, minV, origin.x + size.x, minV + size.y);
}

// One local shadow tile: _info = slot, texel size per unit distance, depth bias, normal bias.
float localShadow(Surface _s, vec3 _L, float _distance, vec4 _info, float _tile)
{
	float texelWorld = _info.y * _distance;
	vec3 position = _s.position + shadowReceiverOffset(_s, _L, texelWorld, _info.z, _info.w);
	vec4 coord = mul(u_localShadowMatrix[int(_tile)], vec4(position, 1.0));
	if (coord.w <= 0.0)
	{
		return 1.0;
	}
	vec3 projected = coord.xyz / coord.w;
	vec4 rect = localShadowRect(_tile);
	vec2 texel = u_spotShadowParams.xy;
	vec2 lo = rect.xy + texel * 1.5;
	vec2 hi = rect.zw - texel * 1.5;
	float sum = 0.0;
	for (int y = -1; y <= 1; ++y)
	{
		for (int x = -1; x <= 1; ++x)
		{
			vec2 uv = clamp(projected.xy + vec2(float(x), float(y)) * texel, lo, hi);
			sum += shadowCompare(s_spotShadowMap, vec3(uv, projected.z));
		}
	}
	return sum / 9.0;
}

float spotShadow(Surface _s, vec3 _L, float _distance, vec4 _info)
{
	return localShadow(_s, _L, _distance, _info, _info.x);
}

// Point lights: the cube face the fragment falls in (by the light->fragment direction's major axis).
float pointShadow(Surface _s, vec3 _L, float _distance, vec4 _info)
{
	vec3 v = -_L;
	vec3 a = abs(v);
	float face;
	if (a.x >= a.y && a.x >= a.z)
	{
		face = v.x > 0.0 ? 0.0 : 1.0;
	}
	else if (a.y >= a.z)
	{
		face = v.y > 0.0 ? 2.0 : 3.0;
	}
	else
	{
		face = v.z > 0.0 ? 4.0 : 5.0;
	}
	return localShadow(_s, _L, _distance, _info, 4.0 + _info.x * 6.0 + face);
}

// Light data texels: 0 position.xyz range | 1 colour.rgb type (1 point, 2 spot, 3 bar, 4 box, 5 rectangle)
// | 2 direction.xyz cosOuter | 3 cosInner, bar radius, near-field area | 4 shadow info
// | 5/6/7 world X/Y/Z axis.xyz, half dimension. Bar: X half segment length.
// Closest-source approximation: a continuous capsule/cuboid/face, without extra point lights.
// Surface distance drives falloff; direction points at the closest point on the source.
// Shared by surface, fog and particle lighting so their range and shape agree.
vec4 localLightGeometry(vec3 _position, float _light, vec4 _source, float _type)
{
	vec3 toLight = _source.xyz - _position;
	if (_type < 2.5)
	{
		float distanceSq = dot(toLight, toLight);
		return vec4(toLight * inversesqrt(max(distanceSq, 1e-8)), distanceSq);
	}
	float radius = 0.0;
	if (_type > 2.5)
	{
		vec4 axisX = fetchLightTexel(_light, 5.0);
		vec3 delta = _position - _source.xyz;
		toLight += axisX.xyz * clamp(dot(delta, axisX.xyz), -axisX.w, axisX.w);
		if (_type < 3.5)
		{
			radius = fetchLightTexel(_light, 3.0).y;
		}
		else
		{
			vec4 axisY = fetchLightTexel(_light, 6.0);
			toLight += axisY.xyz * clamp(dot(delta, axisY.xyz), -axisY.w, axisY.w);
			if (_type < 4.5)
			{
				vec4 axisZ = fetchLightTexel(_light, 7.0);
				toLight += axisZ.xyz * clamp(dot(delta, axisZ.xyz), -axisZ.w, axisZ.w);
			}
		}
	}
	float distanceSq = dot(toLight, toLight);
	float distance = max(sqrt(distanceSq) - radius, 0.0);
	// Inside a cuboid, or exactly on the bar axis, use a finite direction towards the centre.
	if (distanceSq < 1e-8 && _type > 2.5)
	{
		toLight = _source.xyz - _position;
		if (dot(toLight, toLight) < 1e-8)
		{
			toLight = vec3(0.0, 1.0, 0.0);
		}
	}
	return vec4(toLight * inversesqrt(max(dot(toLight, toLight), 1e-8)), distance * distance);
}

// Cone falloff shared by spot and rectangle lights: full inside the inner angle, a squared ramp to
// zero at the outer angle (_t2 = direction.xyz cosOuter, _t3.x = cosInner). _L points at the source.
float localLightCone(vec3 _L, vec4 _t2, vec4 _t3)
{
	float cd = dot(-_L, _t2.xyz);
	float cone = clamp((cd - _t2.w) / max(_t3.x - _t2.w, 1e-4), 0.0, 1.0);
	return cone * cone;
}

// Rectangles emit from the front face only, through a feathered cone measured from the closest
// point on the face (so the beam is the face swept along the cone, a rounded frustum that starts at
// the full panel size). The explicit plane test also excludes points exactly on the face, where the
// closest-source direction is undefined. Extended emitters soften the falloff by their near-field
// area, so surfaces and fog touching the source see a bounded brightness rather than a 1/d^2 spike
// across the whole emitter.
float localLightAttenuation(vec3 _position, vec4 _geometry, float _light, vec4 _source, float _type)
{
	float nearField = _type > 2.5 ? fetchLightTexel(_light, 3.0).z : 0.0;
	float attenuation = distanceAttenuation(_geometry.w, _source.w, nearField);
	if (_type > 4.5)
	{
		vec4 t2 = fetchLightTexel(_light, 2.0);
		if (dot(_position - _source.xyz, t2.xyz) <= 0.0)
		{
			return 0.0;
		}
		attenuation *= localLightCone(_geometry.xyz, t2, fetchLightTexel(_light, 3.0));
	}
	return attenuation;
}

vec3 shadeLocalLight(Surface _s, float _light)
{
	vec4 t0 = fetchLightTexel(_light, 0.0);
	vec4 t1 = fetchLightTexel(_light, 1.0);
	vec4 geometry = localLightGeometry(_s.position, _light, t0, t1.w);
	float distanceSq = geometry.w;
	if (distanceSq > t0.w * t0.w)
	{
		return vec3_splat(0.0);
	}
	vec3 L = geometry.xyz;
	float attenuation = localLightAttenuation(_s.position, geometry, _light, t0, t1.w);
	if (t1.w > 1.5 && t1.w < 2.5)
	{
		attenuation *= localLightCone(L, fetchLightTexel(_light, 2.0), fetchLightTexel(_light, 3.0));
		vec4 t4 = fetchLightTexel(_light, 4.0);
		if (t4.x > -0.5 && attenuation > 0.0)
		{
			attenuation *= spotShadow(_s, L, sqrt(distanceSq), t4);
		}
	}
	else if (t1.w < 1.5 && attenuation > 0.0)
	{
		vec4 t4 = fetchLightTexel(_light, 4.0);
		if (t4.x > -0.5)
		{
			attenuation *= pointShadow(_s, L, sqrt(distanceSq), t4);
		}
	}
	return shadeLight(_s, L, t1.rgb * attenuation);
}

// The cluster at a full-resolution pixel measured from the top-left of the view: x first index
// into the cluster index list, y light count.
vec2 clusterRangeAt(vec2 _pixel, float _viewZ)
{
	vec2 pixel = _pixel;
	float tileX = clamp(floor(pixel.x / u_clusterParams.x), 0.0, u_clusterGrid.x - 1.0);
	float tileY = clamp(floor(pixel.y / u_clusterParams.y), 0.0, u_clusterGrid.y - 1.0);
	float slice = clamp(floor(log(max(_viewZ, 1e-4)) * u_clusterParams.z + u_clusterParams.w), 0.0, u_clusterGrid.z - 1.0);
	vec2 gridUv = vec2((tileX + tileY * u_clusterGrid.x + 0.5) / (u_clusterGrid.x * u_clusterGrid.y), (slice + 0.5) / u_clusterGrid.z);
	vec4 cluster = texture2DLod(s_clusterGrid, gridUv, 0.0);
	return vec2(cluster.x, min(cluster.y, float(MAX_LIGHTS_PER_CLUSTER)));
}

// This fragment's cluster.
vec2 clusterRange(vec2 _fragCoord, float _viewZ)
{
	vec2 pixel = _fragCoord;
	if (u_clusterGrid.w > 0.5)
	{
		pixel.y = u_viewRect.w - pixel.y;
	}
	return clusterRangeAt(pixel, _viewZ);
}

// The light at position _i of a cluster's list.
float clusterLight(vec2 _range, int _i)
{
	float index = _range.x + float(_i);
	vec2 indexUv = vec2((mod(index, CLUSTER_INDEX_WIDTH) + 0.5) / CLUSTER_INDEX_WIDTH, (floor(index / CLUSTER_INDEX_WIDTH) + 0.5) / CLUSTER_INDEX_HEIGHT);
	return texture2DLod(s_clusterIndices, indexUv, 0.0).r;
}

// Local lights from this fragment's cluster.
vec3 shadeClusteredLights(Surface _s, vec2 _fragCoord, float _viewZ)
{
	if (u_lightParams.y < 0.5)
	{
		return vec3_splat(0.0);
	}
	vec2 range = clusterRange(_fragCoord, _viewZ);
	int count = int(range.y);
	vec3 color = vec3_splat(0.0);
	for (int i = 0; i < MAX_LIGHTS_PER_CLUSTER; ++i)
	{
		if (i >= count)
		{
			break;
		}
		color += shadeLocalLight(_s, clusterLight(range, i));
	}
	return color;
}

// ---- Participating media (lit particles): no surface normal, light scatters evenly ----

// A stand-in surface facing the light, so the shadow lookups can offset along it.
Surface volumeSurface(vec3 _position, vec3 _L)
{
	Surface s;
	s.position = _position;
	s.normal = _L;
	s.view = _L;
	s.diffuseColor = vec3_splat(1.0);
	s.f0 = vec3_splat(0.0);
	s.roughness = 1.0;
	s.NoV = 1.0;
	return s;
}

// Radiance reaching _position from one local light, shadows included where supported; _toLight
// is the unit direction towards the source (the closest point of an extended emitter).
vec3 volumeLocalLightDir(vec3 _position, float _light, out vec3 _toLight)
{
	_toLight = vec3(0.0, 1.0, 0.0);
	vec4 t0 = fetchLightTexel(_light, 0.0);
	vec4 t1 = fetchLightTexel(_light, 1.0);
	vec4 geometry = localLightGeometry(_position, _light, t0, t1.w);
	float distanceSq = geometry.w;
	if (distanceSq > t0.w * t0.w)
	{
		return vec3_splat(0.0);
	}
	vec3 L = geometry.xyz;
	_toLight = L;
	float attenuation = localLightAttenuation(_position, geometry, _light, t0, t1.w);
	if (t1.w > 1.5 && t1.w < 2.5)
	{
		vec4 t4 = fetchLightTexel(_light, 4.0);
		attenuation *= localLightCone(L, fetchLightTexel(_light, 2.0), fetchLightTexel(_light, 3.0));
		if (t4.x > -0.5 && attenuation > 0.0)
		{
			attenuation *= spotShadow(volumeSurface(_position, L), L, sqrt(distanceSq), t4);
		}
	}
	else if (t1.w < 1.5 && attenuation > 0.0)
	{
		vec4 t4 = fetchLightTexel(_light, 4.0);
		if (t4.x > -0.5)
		{
			attenuation *= pointShadow(volumeSurface(_position, L), L, sqrt(distanceSq), t4);
		}
	}
	return t1.rgb * attenuation;
}

vec3 volumeLocalLight(vec3 _position, float _light)
{
	vec3 toLight;
	return volumeLocalLightDir(_position, _light, toLight);
}

// All light reaching a point in a volume: directional (the sun with its shadow), clustered local
// lights, and ambient. Scattering is isotropic, so a lit particle shows albedo * this.
vec3 volumeLighting(vec3 _position, vec2 _fragCoord, float _viewZ)
{
	vec3 radiance = vec3_splat(0.0);
	for (int i = 0; i < MAX_DIRECTIONAL_LIGHTS; ++i)
	{
		if (float(i) >= u_lightParams.x)
		{
			break;
		}
		vec3 L = -u_dirLightDirection[i].xyz;
		float visibility = 1.0;
		if (i == 0 && u_dirLightDirection[0].w > 0.5)
		{
			visibility = sunShadow(volumeSurface(_position, L), L, _viewZ);
		}
		radiance += directionalRadiance(i, _position) * visibility;
	}
	if (u_lightParams.y > 0.5)
	{
		vec2 range = clusterRange(_fragCoord, _viewZ);
		int count = int(range.y);
		for (int i = 0; i < MAX_LIGHTS_PER_CLUSTER; ++i)
		{
			if (i >= count)
			{
				break;
			}
			radiance += volumeLocalLight(_position, clusterLight(range, i));
		}
	}
	// Direct light, averaged over orientations (half a Lambert lobe), plus the ambient irradiance.
	vec3 color = radiance * (0.5 / PI);
	if (u_envParams.z > 0.5)
	{
		vec3 sky = cubeLod(s_envIrradiance, vec3(0.0, 1.0, 0.0), 0.0).rgb;
		vec3 ground = cubeLod(s_envIrradiance, vec3(0.0, -1.0, 0.0), 0.0).rgb;
		color += (sky * 0.65 + ground * 0.35) * u_envParams.x;
	}
	else
	{
		color += (u_ambientSky.rgb * 0.65 + u_ambientGround.rgb * 0.35) * u_lightParams.z;
	}
	return color;
}

// ---- Fog (see Fog.sh): the sun's shadow in the air, one tap per raymarch step ----

// Sun visibility at a point in the air: the cascade for its view depth, one filtered tap.
float sunShadowVolume(vec3 _position, float _viewZ)
{
	float cascade = sunCascadeIndex(_viewZ);
	if (u_shadowParams.w < 0.5 || u_dirLightDirection[0].w < 0.5 || cascade > 3.5)
	{
		return 1.0;
	}
	vec4 coord = mul(u_shadowMatrix[int(cascade)], vec4(_position, 1.0));
	vec4 rect = shadowTileRect(cascade);
	if (any(lessThan(coord.xy, rect.xy)) || any(greaterThan(coord.xy, rect.zw)) || coord.z >= 1.0)
	{
		return 1.0;
	}
	return shadowCompare(s_shadowMap, coord.xyz);
}

// Hemisphere ambient (replaced by image-based lighting when an environment is available).
vec3 hemisphereAmbient(Surface _s)
{
	float up = _s.normal.y * 0.5 + 0.5;
	vec3 irradiance = mix(u_ambientGround.rgb, u_ambientSky.rgb, up);
	vec3 F = _s.f0 + (max(vec3_splat(1.0 - _s.roughness), _s.f0) - _s.f0) * pow(1.0 - _s.NoV, 5.0);
	return (_s.diffuseColor * (vec3_splat(1.0) - F) + F * 0.5) * irradiance * u_lightParams.z;
}

// Image-based ambient: prefiltered radiance + irradiance with the split-sum BRDF, including the
// multiple-scattering energy compensation (Fdez-Aguera 2019) so rough metals don't darken, and
// specular occlusion from the material / SSAO occlusion (Lagarde 2014).
vec3 ambientLighting(Surface _s, float _occlusion)
{
	if (u_envParams.z < 0.5)
	{
		return hemisphereAmbient(_s) * _occlusion;
	}
	vec2 brdf = texture2DLod(s_brdfLut, vec2(_s.NoV, _s.roughness), 0.0).rg;
	float a = _s.roughness * _s.roughness;
	vec3 R = reflect(-_s.view, _s.normal);
	// Rough lobes lean towards the normal (Frostbite's dominant direction).
	R = normalize(mix(_s.normal, R, (1.0 - a) * (sqrt(1.0 - a) + a)));
	vec3 radiance = cubeLod(s_envSpecular, R, _s.roughness * u_envParams.y).rgb;
	vec3 irradiance = cubeLod(s_envIrradiance, _s.normal, 0.0).rgb;

	vec3 FssEss = _s.f0 * brdf.x + brdf.y;
	float Ems = 1.0 - (brdf.x + brdf.y);
	vec3 Favg = _s.f0 + (vec3_splat(1.0) - _s.f0) / 21.0;
	vec3 FmsEms = Ems * FssEss * Favg / (vec3_splat(1.0) - Favg * Ems);
	vec3 kD = _s.diffuseColor * (vec3_splat(1.0) - FssEss - FmsEms);

	float specularOcclusion = clamp(pow(_s.NoV + _occlusion, exp2(-16.0 * _s.roughness - 1.0)) - 1.0 + _occlusion, 0.0, 1.0);
	return (FssEss * radiance * specularOcclusion + (FmsEms + kD) * irradiance * _occlusion) * u_envParams.x;
}

#endif // __LIGHTING_SH__
