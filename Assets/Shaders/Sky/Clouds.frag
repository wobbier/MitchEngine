$input v_texcoord0

// Volumetric clouds for the camera (see Clouds.sh): this frame's marched samples. The clouds'
// picture is half the screen's resolution and each frame marches one pixel of every 2x2 block of
// it (the four take turns), a sub-pixel jittered ray with jittered samples, into a target half
// that size again: one texel a block. CloudResolve.frag makes the picture of them and of what it
// showed before.
#include "../Common.sh"
#include "Atmosphere.sh"
#include "Clouds.sh"
#include "../Post/PostCommon.sh"

uniform vec4 u_skyBasisRight;       // xyz camera right * tan(half horizontal fov)
uniform vec4 u_skyBasisUp;          // xyz camera up * tan(half vertical fov)
uniform vec4 u_skyBasisForward;     // xyz camera forward, w 1 = render target origin bottom-left
uniform vec4 u_cloudFrame;          // x sample index, yz sub-pixel offset (texels of the picture), w which pixel of each 2x2 block is marched this frame (0..3)
uniform vec4 u_cloudTarget;         // xy the picture's size (texels), zw this target's

vec2 cloudUvToNdc(vec2 _uv)
{
	return vec2(_uv.x * 2.0 - 1.0, u_skyBasisForward.w > 0.5 ? _uv.y * 2.0 - 1.0 : 1.0 - _uv.y * 2.0);
}

vec3 cloudViewDirection(vec2 _uv)
{
	vec2 ndc = cloudUvToNdc(_uv);
	return normalize(u_skyBasisRight.xyz * ndc.x + u_skyBasisUp.xyz * ndc.y + u_skyBasisForward.xyz);
}

void main()
{
	// This texel's block of the picture, and the pixel of it whose turn it is.
	vec2 block = floor(v_texcoord0 * u_cloudTarget.zw);
	vec2 turn = vec2(mod(u_cloudFrame.w, 2.0), floor(u_cloudFrame.w * 0.5));
	vec2 uv = (block * 2.0 + turn + vec2_splat(0.5) + u_cloudFrame.yz) / u_cloudTarget.xy;

	vec3 origin = vec3(u_skyCamera.x, SKY_BOTTOM_RADIUS + u_skyCamera.y, u_skyCamera.z);
	vec3 dir = cloudViewDirection(uv);
	float jitter = fract(interleavedGradientNoise(gl_FragCoord.xy) + u_cloudFrame.x * 0.618034);
	float distance;
	vec4 clouds = cloudMarch(origin, dir, jitter, distance);
	gl_FragData[0] = clouds;
	gl_FragData[1] = vec4(distance < 500.0 ? 1.0 / max(distance, 0.02) : 0.0, 0.0, 0.0, 0.0);
}
