// GPU light cluster build (ME-415; Moonlight::GpuClusterBuilder, GpuClusterBuilder.cpp). Shared by
// ClusterCount.comp, ClusterOffsets.comp and ClusterFill.comp, which write the same grid and index
// textures ClusterBuilder fills on the CPU, so every reader (Lighting.sh's clusterRangeAt and
// clusterLightIndex) is unchanged:
//   1. ClusterCount: per cluster, how many lights it takes (at most CLUSTER_MAX_LIGHTS, the first by
//      light index).
//   2. ClusterOffsets: one group scans the counts in cluster order into list offsets, clamped to the
//      index texture like the CPU build, and writes the grid (offset, count).
//   3. ClusterFill: per cluster, the indices of the lights it takes, in light order, from its offset.
// The CPU does each light's half (ClusterBuilder::Prepare: bounds, slice range, tile rectangle, cone)
// and packs it with the tile corner rays and slice depths into the frame's input texture
// (ClusterBuilder::PackGpuInput, rows from u_clusterBuild.y on). clusterBox and clusterTakesLight are
// ClusterBuilder::ClusterBox and ClusterBuilder::ClusterTakesLight, line for line, so both builds
// make the same lists. Counts and offsets travel as floats (exact to 2^24) in a vec4 buffer.
#include "bgfx_compute.sh"

#define CLUSTER_GRID_X 16u
#define CLUSTER_GRID_Y 9u
#define CLUSTER_GRID_Z 24u
#define CLUSTER_TILES 144u
#define CLUSTER_COUNT 3456u
#define CLUSTER_MAX_LIGHTS 64u
#define CLUSTER_INDEX_WIDTH 1024u
#define CLUSTER_MAX_INDICES 131072u
#define CLUSTER_CORNERS_X 17u
#define CLUSTER_INPUT_WIDTH 256u
#define CLUSTER_INPUT_HEIGHT 64.0
#define CLUSTER_SLICE_TEXEL 170u
#define CLUSTER_LIGHT_TEXEL 256u
#define CLUSTER_LIGHT_TEXELS 5u

SAMPLER2D(s_clusterInput, 0);

// x: prepared lights, y: this build's first row of the input texture.
uniform vec4 u_clusterBuild;

uint clusterUint(float value)
{
	return uint(value + 0.5);
}

vec4 clusterInput(uint texel)
{
	// Point sampled at the texel's centre (RGBA32F, exact).
	vec2 coord = vec2(float(texel % CLUSTER_INPUT_WIDTH), float(texel / CLUSTER_INPUT_WIDTH) + u_clusterBuild.y);
	return texture2DLod(s_clusterInput, (coord + vec2_splat(0.5)) / vec2(float(CLUSTER_INPUT_WIDTH), CLUSTER_INPUT_HEIGHT), 0.0);
}

void clusterBox(uint cluster, out vec3 boxMin, out vec3 boxMax)
{
	uint x = cluster % CLUSTER_GRID_X;
	uint y = (cluster / CLUSTER_GRID_X) % CLUSTER_GRID_Y;
	uint z = cluster / CLUSTER_TILES;
	vec2 depths = clusterInput(CLUSTER_SLICE_TEXEL + z).xy;
	vec2 lo = vec2_splat(3.402823e38);
	vec2 hi = vec2_splat(-3.402823e38);
	for (uint corner = 0u; corner < 4u; ++corner)
	{
		vec4 ray = clusterInput((x + (corner & 1u)) + (y + (corner >> 1u)) * CLUSTER_CORNERS_X);
		vec2 p0 = ray.xy + ray.zw * depths.x;
		vec2 p1 = ray.xy + ray.zw * depths.y;
		lo = min(lo, min(p0, p1));
		hi = max(hi, max(p0, p1));
	}
	boxMin = vec3(lo, depths.x);
	boxMax = vec3(hi, depths.y);
}

// The light's index (into the frame's local lights) of prepared light i.
float clusterLightIndex(uint i)
{
	return clusterInput(CLUSTER_LIGHT_TEXEL + i * CLUSTER_LIGHT_TEXELS + 2u).w;
}

bool clusterTakesLight(uint i, uint cluster, vec3 boxMin, vec3 boxMax)
{
	uint base = CLUSTER_LIGHT_TEXEL + i * CLUSTER_LIGHT_TEXELS;
	vec4 tiles = clusterInput(base + 1u);
	vec4 slices = clusterInput(base + 2u);
	float x = float(cluster % CLUSTER_GRID_X);
	float y = float((cluster / CLUSTER_GRID_X) % CLUSTER_GRID_Y);
	float z = float(cluster / CLUSTER_TILES);
	if (x < tiles.x || x > tiles.y || y < tiles.z || y > tiles.w || z < slices.x || z > slices.y)
	{
		return false;
	}
	vec4 sphere = clusterInput(base);
	vec3 nearest = clamp(sphere.xyz, boxMin, boxMax);
	vec3 delta = sphere.xyz - nearest;
	if (dot(delta, delta) > sphere.w)
	{
		return false;
	}
	if (slices.z < 0.0)
	{
		return true;
	}
	// ClusterBuilder::ConeTouchesBox with 1% and a centimetre of slack.
	vec4 apex = clusterInput(base + 3u);
	vec3 axis = clusterInput(base + 4u).xyz;
	vec3 center = (boxMin + boxMax) * 0.5;
	float radius = length(boxMax - boxMin) * 0.5 * 1.01 + 0.01;
	vec3 toCenter = center - apex.xyz;
	float lengthSquared = dot(toCenter, toCenter);
	float reach = apex.w + radius;
	if (lengthSquared > reach * reach)
	{
		return false;
	}
	float along = dot(toCenter, axis);
	if (along < -radius)
	{
		return false;
	}
	float cosOuter = clamp(slices.z, 0.0, 1.0);
	float sinOuter = sqrt(1.0 - cosOuter * cosOuter);
	float across = length(toCenter - axis * along);
	return cosOuter * across - along * sinOuter <= radius;
}
