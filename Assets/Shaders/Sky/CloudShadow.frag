$input v_texcoord0

// The sun's cloud shadow map (DynamicSky::RenderCloudShadow): for points on a level sheet at the
// camera's height, a few kilometres square round it, how much of the sun's light the clouds
// between each and the sun let through. The scene's shaders read it per receiver
// (Lighting.sh directionalCloudShadow), so cloud shadows lie in patches on the ground and stand
// in the fog as shafts. Written to the blue channel of the environment BRDF table's texture,
// which had it spare: the lit shaders have no sampler stage left for a texture of its own.
#include "../Common.sh"
#include "Atmosphere.sh"
#include "Clouds.sh"

uniform vec4 u_cloudShadowMap;  // xy the sky position (km: x, z) the map is centred on, z its width (km), w how much of the sun the high deck takes at its thickest

#define CLOUD_SHADOW_STEPS 16

void main()
{
	vec3 sunDir = u_skySun.xyz;
	vec2 xz = u_cloudShadowMap.xy + (v_texcoord0 - 0.5) * u_cloudShadowMap.z;
	vec3 pos = vec3(xz.x, SKY_BOTTOM_RADIUS + u_skyCamera.y, xz.y);
	float transmittance = 1.0;
	// The layer and the heaps: even samples up the sun's way through the shell they stand in,
	// as soft as any light finds them and without their erosion (a shadow has no use for it).
	float from = cloudAbove(pos);
	float shell = cloudShellDepth();
	if ((u_cloudLayer.z > 0.0 || u_cloudHeaps.x > 0.0) && from < shell && sunDir.y > 0.0)
	{
		float start = max(-from, 0.0) / sunDir.y;
		float dt = ((shell - from) / sunDir.y - start) / float(CLOUD_SHADOW_STEPS);
		float depth = 0.0;
		for (int i = 0; i < CLOUD_SHADOW_STEPS; ++i)
		{
			vec3 p = pos + sunDir * (start + (float(i) + 0.5) * dt);
			float above = cloudAbove(p);
			float unit;
			float height;
			float form = cloudForm(p, above, unit, height);
			depth += cloudDensityAbout(form, height, dt) * dt;
		}
		transmittance = exp(-depth * u_cloudLayer.w);
	}
	if (u_cloudHeaps.z > 0.0)
	{
		float distance;
		transmittance *= mix(1.0, cloudHighDeck(pos, sunDir, vec3_splat(0.0), distance).a, u_cloudShadowMap.w);
	}
	gl_FragColor = vec4(0.0, 0.0, transmittance, 1.0);
}
