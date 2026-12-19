$input v_texcoord0

// The clouds' picture for the camera, at half the screen's resolution, made of this frame's
// marched samples (Clouds.frag: one pixel of every 2x2 block) and of what the picture showed
// before. The pixel whose turn it was takes its sample, blended into its history; the other
// three keep theirs. "Before" is last frame's picture where the cloud this pixel shows was on
// screen then: the camera's turn, and for cloud a known distance off (kept beside the picture)
// its travel and the wind's too (u_cloudMotion), so flying past or down through cloud doesn't
// drag last frame's picture along with the camera.
// What a pixel keeps is held to what this frame's samples round it show (the least and the most
// of each channel over the nine nearest), and follows them as they change: where the light has
// turned, a cloud has grown or the view has moved on, the old picture would otherwise stand
// dotted with new samples until every pixel's turn had come round a few times. A pixel with
// nothing to go on (the first frame, a camera cut, the edge of a turning view) is drawn from
// the samples round it.
#include "../Common.sh"

uniform vec4 u_skyBasisRight;       // xyz camera right * tan(half horizontal fov)
uniform vec4 u_skyBasisUp;          // xyz camera up * tan(half vertical fov)
uniform vec4 u_skyBasisForward;     // xyz camera forward, w 1 = render target origin bottom-left
uniform vec4 u_cloudHistoryRight;   // xyz last frame's right / tan(half horizontal fov), w 1 = history valid
uniform vec4 u_cloudHistoryUp;      // xyz last frame's up / tan(half vertical fov), w weight of a newly marched sample
uniform vec4 u_cloudHistoryForward; // xyz last frame's forward, w the share of the samples' change that the pixels between them take
uniform vec4 u_cloudFrame;          // w which pixel of each 2x2 block was marched this frame (0..3)
uniform vec4 u_cloudTarget;         // xy the picture's size (texels), zw the marched samples'
uniform vec4 u_cloudMotion;         // xyz how far the camera has moved against the clouds since last frame (km)
SAMPLER2D(s_cloudMarched, 0);           // this frame's samples: rgb light, a transmittance
SAMPLER2D(s_cloudMarchedDistance, 1);   // r 1 / the distance (km) to the cloud in each; 0 with none
SAMPLER2D(s_cloudHistory, 3);
SAMPLER2D(s_cloudHistoryDistance, 10);  // the same for each texel of the history

// How far outside what the samples round a pixel show its history may lie (of their spread):
// they are nine points, and the pixel a tenth one between them.
#define CLOUD_KEEP_MARGIN 0.15

vec2 cloudUvToNdc(vec2 _uv)
{
	return vec2(_uv.x * 2.0 - 1.0, u_skyBasisForward.w > 0.5 ? _uv.y * 2.0 - 1.0 : 1.0 - _uv.y * 2.0);
}

vec2 cloudNdcToUv(vec2 _ndc)
{
	return vec2(_ndc.x * 0.5 + 0.5, u_skyBasisForward.w > 0.5 ? _ndc.y * 0.5 + 0.5 : 0.5 - _ndc.y * 0.5);
}

vec3 cloudViewDirection(vec2 _uv)
{
	vec2 ndc = cloudUvToNdc(_uv);
	return normalize(u_skyBasisRight.xyz * ndc.x + u_skyBasisUp.xyz * ndc.y + u_skyBasisForward.xyz);
}

// Where a point (relative to the camera now) was in last frame's picture; false if outside it.
bool cloudHistoryUv(vec3 _point, out vec2 _uv)
{
	vec3 previous = vec3(dot(_point, u_cloudHistoryRight.xyz), dot(_point, u_cloudHistoryUp.xyz), dot(_point, u_cloudHistoryForward.xyz));
	_uv = cloudNdcToUv(previous.xy / max(previous.z, 1e-4));
	return previous.z > 1e-4 && _uv.x >= 0.0 && _uv.y >= 0.0 && _uv.x <= 1.0 && _uv.y <= 1.0;
}

void main()
{
	vec2 uv = v_texcoord0;
	vec2 pixel = floor(uv * u_cloudTarget.xy);
	vec2 block = floor(pixel * 0.5);
	vec2 turn = vec2(mod(u_cloudFrame.w, 2.0), floor(u_cloudFrame.w * 0.5));
	vec2 within = abs(pixel - block * 2.0 - turn);
	bool marched = within.x < 0.5 && within.y < 0.5;
	vec2 texel = vec2_splat(1.0) / u_cloudTarget.zw;

	// This frame's samples: this pixel's own, if it was its turn (each sample lies at its
	// block's marched pixel), and the least, the most and the average over the nine blocks
	// about it.
	vec2 sampleUv = ((pixel - turn) * 0.5 + vec2_splat(0.5)) * texel;
	vec4 fresh = texture2DLod(s_cloudMarched, sampleUv, 0.0);
	float freshNearness = texture2DLod(s_cloudMarchedDistance, sampleUv, 0.0).r;
	vec2 blockUv = (block + vec2_splat(0.5)) * texel;
	vec4 least = texture2DLod(s_cloudMarched, blockUv, 0.0);
	vec4 most = least;
	vec4 smoothed = least;
	for (int j = -1; j <= 1; ++j)
	{
		for (int i = -1; i <= 1; ++i)
		{
			if (i != 0 || j != 0)
			{
				vec4 beside = texture2DLod(s_cloudMarched, blockUv + vec2(float(i), float(j)) * texel, 0.0);
				least = min(least, beside);
				most = max(most, beside);
				smoothed += beside;
			}
		}
	}
	// (All nine evenly: their jitters are spread evenly over a step between them, so their
	// average is the nearest thing to a ray with nine times the samples.)
	smoothed /= 9.0;
	vec4 margin = (most - least) * CLOUD_KEEP_MARGIN;
	least -= margin;
	most += margin;

	// What this pixel showed last frame, and what the nine pixels the samples about it were
	// marched for showed, averaged.
	bool known = false;
	vec4 before = vec4(0.0, 0.0, 0.0, 1.0);
	vec4 beforeSampled = before;
	float beforeNearness = 0.0;
	if (u_cloudHistoryRight.w > 0.5)
	{
		// The cloud here is about as far off as what last frame had in this direction.
		vec3 centre = cloudViewDirection(uv);
		vec2 historyUv;
		if (cloudHistoryUv(centre, historyUv))
		{
			float nearness = texture2DLod(s_cloudHistoryDistance, historyUv, 0.0).r;
			known = true;
			// (Its own branch: an "or" with the lookup as its second half runs the lookup either
			// way once the shader is cross-compiled, and with no cloud there that is a division
			// by nothing and a history read from nowhere.)
			if (nearness > 0.002)
			{
				vec2 movedUv;
				known = cloudHistoryUv(centre / nearness + u_cloudMotion.xyz, movedUv);
				historyUv = movedUv;
			}
			if (known)
			{
				before = texture2DLod(s_cloudHistory, historyUv, 0.0);
				beforeNearness = texture2DLod(s_cloudHistoryDistance, historyUv, 0.0).r;
				// (The picture at the nine pixels this frame's samples about this one were
				// marched for: exactly those, so that what the samples and the picture
				// differ by there is what has changed and nothing else. Averaged any other
				// way the difference holds some of the picture's own detail, and adding
				// that back to it frame after frame drew it out into stripes.)
				vec2 toSample = (block * 2.0 + turn - pixel) / u_cloudTarget.xy;
				vec2 apart = vec2_splat(2.0) / u_cloudTarget.xy;
				beforeSampled = vec4_splat(0.0);
				for (int j = -1; j <= 1; ++j)
				{
					for (int i = -1; i <= 1; ++i)
					{
						beforeSampled += texture2DLod(s_cloudHistory, historyUv + toSample + vec2(float(i), float(j)) * apart, 0.0);
					}
				}
				beforeSampled /= 9.0;
			}
		}
	}

	// With nothing to go on, the averaged samples: soft, and the picture sharpens from them
	// over the next few frames (one sample alone is as noisy as one jittered ray: at a cloud's
	// thin edge it is cloud or sky by where its steps happened to fall, and a picture made of
	// single samples is hatched with them).
	vec4 clouds = smoothed;
	float nearness = freshNearness;
	if (known)
	{
		// Held to this frame's samples, and following them. Every pixel takes a share
		// (u_cloudHistoryForward.w) of what the samples about it have changed by since the
		// picture was made: the samples averaged, less the picture averaged as widely. So the
		// whole picture follows a sky that changes, a light turning or a cloud growing, every
		// frame and not one pixel in four (which showed the old picture dotted with the new),
		// and each pixel keeps the detail that is its own: only the change is spread, and only
		// what several samples agree on.
		vec4 kept = clamp(before, least, most);
		vec4 spread = most - least + max(abs(most), vec4_splat(0.02)) * 0.1;
		vec4 followed = max(kept + (smoothed - clamp(beforeSampled, least, most)) * u_cloudHistoryForward.w, vec4_splat(0.0));
		followed.a = min(followed.a, 1.0);
		if (marched)
		{
			// The pixel whose turn it was takes its own sample too (u_cloudHistoryUp.w of it),
			// which is where the picture's finest detail comes from.
			followed = mix(followed, fresh, u_cloudHistoryUp.w);
		}
		// What had to be held far in was another picture: there the averaged samples
		// themselves (the held-in value is the same for a whole block of pixels, which showed
		// the blocks).
		vec4 beyond = abs(before - kept) / spread;
		float renewed = saturate(max(max(beyond.x, beyond.y), max(beyond.z, beyond.w)) * 2.0);
		clouds = mix(followed, smoothed, renewed);
		nearness = mix(beforeNearness, freshNearness, max(renewed, marched ? u_cloudHistoryUp.w : 0.0));
	}
	gl_FragData[0] = clouds;
	gl_FragData[1] = vec4(nearness, 0.0, 0.0, 0.0);
}
