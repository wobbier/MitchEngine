$input v_worldPos, v_normal, v_tangent, v_bitangent, v_texcoord0, v_viewPos, v_foliage

// Depth prepass of MitchTree bark and leaves (FoliageMaterial::GetDepthPrepassProgram): Foliage.frag's
// alpha cutout and nothing else, after Foliage.vert (the colour pass's own vertex shader, wind and
// all), so both passes rasterize the same depth and the colour pass shades each pixel of a crown
// once. Same inputs as Foliage.frag, in the same order (the stages link by position on D3D). Keep
// the cutout identical to Foliage.frag's: a fragment one keeps and the other drops shows as a hole
// or a speck.
#include "Common.sh"

SAMPLER2D(s_texDiffuse, 0);
SAMPLER2D(s_texAlpha, 2);

uniform vec4 u_baseColor;   // linear rgb, opacity
uniform vec4 u_emissive;    // rgb linear * intensity, w alpha cutoff (0 = off)
uniform vec4 u_uvTransform; // xy tiling, zw offset

void main()
{
	if (u_emissive.w > 0.0)
	{
		vec2 uv = v_texcoord0 * u_uvTransform.xy + u_uvTransform.zw;
		vec4 base = toLinear(texture2D(s_texDiffuse, uv)) * u_baseColor;
		float alpha = base.a * texture2D(s_texAlpha, uv).r;
		if (alpha < u_emissive.w)
		{
			discard;
		}
	}
	gl_FragColor = vec4_splat(0.0);
}
