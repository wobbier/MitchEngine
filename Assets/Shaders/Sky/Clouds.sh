#ifndef __CLOUDS_SH__
#define __CLOUDS_SH__
// Volumetric clouds in a shell above the planet. Their forms are made on the CPU (DynamicSky grows
// cumulus out of bubbles and bakes them into a volume of signed depths) and placed by a weather
// map and a rank map; a ray crosses clear air by those depths (sphere tracing), and from where a
// form is near the depth is carved by tiling noise volumes into lobes and billows, lit by the sun
// and the moon through the cloud in the way (Hillaire's 2016 energy-conserving integration,
// Wrenninge's multiple-scattering octaves, and a term for how squarely the surface faces the
// light) plus the sky's and the ground's light. The layer's cumulus, cumulus congestus (heaps)
// and cumulonimbus towers far off are the same forms at three sizes; a thin high deck of cirrus
// lies far above. Needs Atmosphere.sh.

uniform vec4 u_cloudLayer;  // x base altitude (km), y top altitude (km), z coverage 0..1, w extinction per km at full density
uniform vec4 u_cloudWind;   // xy horizontal distance the wind has carried the clouds (km), z shape evolution (km), w ambient strength
uniform vec4 u_cloudMarch;  // x view samples, y light samples, z longest march (km), w how much air a far cloud stands in (1: as much as there is)
uniform vec4 u_cloudConvection; // x convection 0..1 (cumulonimbus towers far off), y wind angle (radians from +Z towards +X), z clearing 0..1 round the viewer, w clearing radius (km)
uniform vec4 u_cloudHeaps;      // x heaps 0..1, y the tallest heap's top above the cloud base (km), z high cloud 0..1, w high cloud altitude (km)
uniform vec4 u_cloudTowers;     // x how much of their ranks' shrinking the convection gives the towers back (units), y the tallest tower's top above the cloud base (km), z none nearer the viewer than this (km), w the heaps' clearing 0..1
uniform vec4 u_cloudField;      // what the cover does to the layer's forms: x how much of their ranks' shrinking it gives back (units), y how far it swells them; zw the heaps'
uniform vec4 u_cloudQuality;    // how finely they are drawn (DynamicSky CloudLevels): x the fine step's length (1 standard; less: finer), y how far from the viewer the finest billows are carved (km), z how many of the samples toward a light are carved as the eye sees the cloud, w how much longer each of those samples is than the one before

SAMPLER3D(s_cloudShape, 4);     // r Perlin-Worley
SAMPLER3D(s_cloudDetail, 5);    // r billows, g finer billows, b wisps, a a smooth noise
SAMPLER2D(s_cloudWeather, 6);   // r the layer's cover over tens of kilometres, g the heaps', ba a warp
SAMPLER3D(s_cloudField, 7);     // the cloud forms: r the layer's cumulus, g the heaps (see cloudForm)
SAMPLER2D(s_cloudHigh, 9);      // the high deck: r cirrus fibres drawn out along +x, g ripples
SAMPLER2D(s_cloudRank, 8);      // how late the cloud over each point comes up as the cover rises: r the layer's, g the heaps'; ba where the heap over it stands, from there
SAMPLER2D(s_cloudApart, 3);     // how far each point of the ground is from where another heap's ground begins (of CLOUD_FIELD_APART units)

#define CLOUD_WEATHER_TILE 60.0   // km covered by the weather map
// The cloud forms (DynamicSky kField*): a tiling volume of cumulus standing on the cloud base, in
// units of the tallest (the layer's thickness, the heap height). A texel holds how deep inside a
// cloud it lies (negative outside: how far out). The rank map shrinks each cloud by its rank and
// the cover gives that back, so the clouds come up one after another and grow to full size.
#define CLOUD_FIELD_LAYER_WIDTH 8.0   // units across the tile
#define CLOUD_FIELD_HEAP_WIDTH 4.0
#define CLOUD_FIELD_BOTTOM -0.125     // units above the cloud base at the volume's floor
#define CLOUD_FIELD_SPAN 1.25         // units from its floor to its top
#define CLOUD_FIELD_TOP 1.1           // no cloud stands taller than this (the tallest are grown to 0.9; an overcast swells them)
#define CLOUD_FIELD_LOW -1.5          // the depth a texel of 0 holds
#define CLOUD_FIELD_RANGE 2.1         // and how much more a texel of 1 does
#define CLOUD_FIELD_GROWTH 0.35       // units the last cloud to come up has shrunk with no cover
#define CLOUD_FIELD_VARIATION 0.22    // the weather map moves what the cover gives back this much either way (units)
#define CLOUD_FIELD_CLEARING 1.2      // and the clearing takes this much off the layer's forms
// Toward an overcast the cover swells the layer's forms until they close up. All of the swell
// reaches a form at CLOUD_SWELL_WHOLE of the layer's height and none of it above
// CLOUD_SWELL_NONE: the clouds join into a deck from the base up while their tops stay the
// cumulus they are, standing out of it. Swollen the same all the way up, every top went into
// the ceiling (CLOUD_FIELD_TOP) and was cut off flat there: a cloud sea of mesas, from above.
// (The steeper the fall-off, the more the forms' distances are bent: with these, by at most
// about as much again as they are, which CLOUD_STEP_SAFE still covers.)
#define CLOUD_SWELL_WHOLE 0.0
#define CLOUD_SWELL_NONE 0.6
#define CLOUD_FIELD_CLEARING_REACH 1.6    // the clearing's edge is at least this many units wide
// The heaps' clearing goes by where each heap stands, so a heap is there whole or not at all.
#define CLOUD_HEAP_SPREAD 0.8         // units from where a heap stands to the furthest of it
#define CLOUD_HEAP_CLEARING_FADE 1.2  // units past the clearing over which they come back, the first to come up first
#define CLOUD_HEAP_CLEARING_RANK 1.5  // added to the ranks of those inside it (more than any rank and what the cover gives back)
// Clear air is crossed by a smaller level of the volume (see cloudFormUnder): which, and how far
// from the full one's depths its averages can be (units: the layer's texels are twice as wide).
#define CLOUD_FIELD_COARSE 2.0
#define CLOUD_FIELD_COARSE_LAYER 0.14
#define CLOUD_FIELD_COARSE_HEAP 0.1
#define CLOUD_FIELD_HEAP_STEEP 8.0    // a heap comes up this many times faster than the layer's clouds do: whole or not at all (a heap half come up is a pin, or flakes)
#define CLOUD_FIELD_WARP 0.9          // km: the forms are read up to this far from where they stand
// The carving: lobes a few hundred metres across (the shape volume), billows of tens of metres on
// them (wisps instead toward the base), and near the viewer the finest ones.
#define CLOUD_LOBE 0.13           // km a lobe stands out of (or is cut into) a form, on the tallest clouds
#define CLOUD_LOBE_TILE 1.7       // km covered by the shape volume
#define CLOUD_LOBE_LEVEL 0.6      // how much of the shape volume cuts in (the rest stands out)
#define CLOUD_BILLOW 0.05
#define CLOUD_DETAIL_TILE 0.42    // km covered by the detail volume
#define CLOUD_FINE 0.014
#define CLOUD_FINE_SCALE 4.3      // times finer than the billows
// (How near the viewer the finest are carved: u_cloudQuality.y.)
// A cloud thickens from its surface inward over this depth (km): sooner in its crown, which
// stands crisp against the sky, than at its base.
#define CLOUD_SOFT_TOP 0.012
#define CLOUD_SOFT_BASE 0.055
#define CLOUD_BASE_DENSITY 0.45   // of the crown's
// Cumulonimbus: the heaps' forms again, many times the size, far from the viewer.
#define CLOUD_TOWER_WIDTH 4.0     // units across the tile (the heaps')
#define CLOUD_TOWER_FADE 14.0     // km past the nearest they may stand over which they come up to full size
#define CLOUD_TOWER_NEAR 0.5      // added to the ranks nearer than that (more than any rank: none left at the nearest)
#define CLOUD_TOWER_SPREAD 5.5    // km from where a tower stands to the furthest of it: nothing of one is nearer the viewer than the nearest they may stand, less this
#define CLOUD_TOWER_MARGIN 0.3     // km past that ring the towers count as being, from inside it (more than their carving reaches)
#define CLOUD_FIELD_CENTRE 4.0    // units from one end to the other of the rank map's cloud centres
#define CLOUD_FIELD_APART 1.0     // units the ground map holds at most
// The high deck.
#define CLOUD_HIGH_REACH 400.0    // km it is drawn out to
#define CLOUD_HIGH_OPACITY 0.85
#define CLOUD_HIGH_DEPTH 9.0      // the deck's optical depth where all its fibres lie over one another, at full cover
#define CLOUD_HIGH_FIBRE 0.3      // how much of a band is left where the finer fibres are faintest
#define CLOUD_HIGH_HAIR 0.5       // and where the hairs are
#define CLOUD_HIGH_GLOW 0.11      // light the deck's ice scatters every way, many times over (beside the sun's own, forward): what keeps it white against the sky away from the sun
#define CLOUD_HIGH_TILE 48.0      // km the deck's picture covers as its broad fibres
#define CLOUD_SILVER_LINING 0.08
// Sky light on a sample falls off with its depth in the cloud: this much of the extinction.
#define CLOUD_AMBIENT_DEPTH 0.35
// The light scattered more than once off a patch of cloud that faces away from the light, next
// to one square on to it (cloudLightScattering).
#define CLOUD_FACING_LEAST 0.4
// The march (cloudLayerMarch): clear air is crossed by the forms' own distances; from where a
// cloud may begin, in fine steps of a few metres near the viewer and a couple of pixels further off.
#define CLOUD_STEP_NEAR 0.01      // km
#define CLOUD_STEP_DISTANCE 0.0045 // of the distance from the viewer
#define CLOUD_STEP_OPAQUE 2.0     // times longer, by the time the cloud in front lets nothing through
#define CLOUD_STEP_SAFE 0.4       // of the distance to the nearest form, where the ranks or a clearing bend the distances
#define CLOUD_STEP_REACH 0.16     // km a cloud's carving can reach past where its ground begins
#define CLOUD_STEP_EDGE 4.0       // fine steps at a time, at the least, over the ground of a cloud that is gone
#define CLOUD_STEP_STRAIGHT 0.75  // and where only the warp does
#define CLOUD_STEP_CARVED 0.35    // of how far outside the carved cloud a sample near a form lies
#define CLOUD_STEP_FAR 6.0        // km: clear air in the layer is crossed in steps that much longer again for every this far off (a thin layer seen from tens of kilometres is a sheet: its forms' own distances would have a ray take hundreds of steps along it)
#define CLOUD_FULL_STEPS 128.0    // the budget the fine step is for (fewer: coarser)
#define CLOUD_MOST_STEPS 256      // iterations a ray can be given at all (a finer step needs more of them)
// Toward a light: the first step from a sample (km). (How much longer each next one is, and how
// many there can be: u_cloudQuality.w, CLOUD_MOST_LIGHT_STEPS.)
#define CLOUD_LIGHT_STEP 0.03
#define CLOUD_LIGHT_NEAR 0.012
#define CLOUD_MOST_LIGHT_STEPS 12

// How much of the layer's clearing round the viewer reaches a point (km, planet-centred), for
// clouds _unit kilometres tall: all of it inside the clearing, none far outside, and in between
// over a stretch as wide as those clouds are tall (at least), so that what stands at its edge is
// worn down to a slope and not cut through.
float cloudClearing(vec3 _pos, float _unit)
{
	if (u_cloudConvection.z <= 0.0)
	{
		return 0.0;
	}
	float radius = max(u_cloudConvection.w, 1e-3);
	float d = length(_pos.xz - u_skyCamera.xz);
	return u_cloudConvection.z * (1.0 - smoothstep(radius * 0.35, radius * 0.35 + max(radius * 1.25, _unit * CLOUD_FIELD_CLEARING_REACH), d));
}

// Kilometres above the cloud base.
float cloudAbove(vec3 _pos)
{
	return length(_pos) - SKY_BOTTOM_RADIUS - u_cloudLayer.x;
}

// How far above the base there can be cloud at all (km): the layer's top, the tallest heap's or
// the tallest tower's.
float cloudShellDepth()
{
	float depth = u_cloudLayer.z > 0.0 ? u_cloudLayer.y - u_cloudLayer.x : 0.0;
	depth = u_cloudHeaps.x > 0.0 ? max(depth, u_cloudHeaps.y) : depth;
	depth = u_cloudConvection.x > 0.0 ? max(depth, u_cloudTowers.y) : depth;
	return depth * CLOUD_FIELD_TOP;
}

// The fine step (km) _t kilometres along a ray.
float cloudStep(float _t, float _scale)
{
	return max(CLOUD_STEP_NEAR, _t * CLOUD_STEP_DISTANCE) * _scale;
}

// The highest top (km above the cloud base) of a kind of cloud that lies below _above: the next
// one a ray coming down meets. Negative: none.
float cloudTopBelow(float _above)
{
	float top = -1.0;
	float thickness = (u_cloudLayer.y - u_cloudLayer.x) * CLOUD_FIELD_TOP;
	if (u_cloudLayer.z > 0.0 && thickness < _above)
	{
		top = thickness;
	}
	float tallest = u_cloudHeaps.y * CLOUD_FIELD_TOP;
	if (u_cloudHeaps.x > 0.0 && tallest < _above)
	{
		top = max(top, tallest);
	}
	float highest = u_cloudTowers.y * CLOUD_FIELD_TOP;
	if (u_cloudConvection.x > 0.0 && highest < _above)
	{
		top = max(top, highest);
	}
	return top;
}

// What the cover does to the forms over a point of the ground, which changes over kilometres
// and not from one sample of a cloud to the next (a march works it out once a step, and the
// samples it takes toward a light from there go by the same): _warp, how far off (km) the forms
// are read, and _shrink, the depth (units) taken off the layer's forms (x), the heaps' (y) and
// the towers' (z): what their ranks took less what the cover gives back, and the clearing.
// _bent: whether any of that changes over the ground there, which is what bends the forms'
// distances (a march strides further where nothing does): 0 no, 1 gently, 2 steeply (a heap's
// or a tower's rank). _apart: with a heap or a tower there shrunk or gone, how far (km) its own
// ground goes on from there: what its form says there is how far its own skin has shrunk
// away, and nothing about the cloud that stands next to it, but nothing of that one lies this
// side of where its ground begins (1000 with none shrunk).
void cloudCover(vec3 _pos, out vec2 _warp, out vec3 _shrink, out float _bent, out float _apart)
{
	_apart = 1e3;
	vec2 xz = _pos.xz + u_cloudWind.xy;
	vec4 weather = texture2DLod(s_cloudWeather, xz / CLOUD_WEATHER_TILE, 0.0);
	_warp = (weather.ba - 0.5) * (2.0 * CLOUD_FIELD_WARP);
	vec2 warped = xz + _warp;
	vec2 variation = (weather.rg - 0.5) * (2.0 * CLOUD_FIELD_VARIATION);
	_shrink = vec3_splat(0.0);
	float varied = 0.0;
	float steep = 0.0;
	if (u_cloudLayer.z > 0.0)
	{
		float thickness = u_cloudLayer.y - u_cloudLayer.x;
		float rank = texture2DLod(s_cloudRank, warped / (CLOUD_FIELD_LAYER_WIDTH * thickness), 0.0).r;
		float ranked = max(rank * CLOUD_FIELD_GROWTH - u_cloudField.x - variation.x, 0.0);
		float clearing = cloudClearing(_pos, thickness) * CLOUD_FIELD_CLEARING;
		_shrink.x = ranked - u_cloudField.y + clearing;
		// (A swell changes with height, cloudFormUnder: that bends the distances as well.)
		varied += ranked + clearing + u_cloudField.y;
	}
	if (u_cloudHeaps.x > 0.0)
	{
		vec2 uv = warped / (CLOUD_FIELD_HEAP_WIDTH * u_cloudHeaps.y) + vec2(0.37, 0.59);
		vec4 ranks = texture2DLod(s_cloudRank, uv, 0.0);
		// Their clearing: by how far from the viewer the heap over this point stands, the same
		// for every point of it (by how far off the point is, a heap at the edge would be cut
		// through, and one would swell out of nothing as the viewer came by).
		float cleared = 0.0;
		if (u_cloudTowers.w > 0.0)
		{
			vec2 centre = _pos.xz + (ranks.ba - 0.5) * (CLOUD_FIELD_CENTRE * u_cloudHeaps.y);
			float inside = u_cloudConvection.w + CLOUD_HEAP_SPREAD * u_cloudHeaps.y;
			cleared = u_cloudTowers.w * (1.0 - smoothstep(inside, inside + CLOUD_HEAP_CLEARING_FADE * u_cloudHeaps.y, length(centre - u_skyCamera.xz))) * CLOUD_HEAP_CLEARING_RANK;
		}
		float ranked = max(ranks.g * CLOUD_FIELD_GROWTH - u_cloudField.z - variation.y + cleared, 0.0) * CLOUD_FIELD_HEAP_STEEP;
		_shrink.y = ranked - u_cloudField.w;
		steep += ranked;
		if (ranked > 0.0)
		{
			_apart = texture2DLod(s_cloudApart, uv, 0.0).r * (CLOUD_FIELD_APART * u_cloudHeaps.y);
		}
	}
	if (u_cloudConvection.x > 0.0)
	{
		// None nearer the viewer than they may stand: there, as far off as that ring is (and
		// the forms aren't read at all: cloudFormUnder).
		float ring = u_cloudTowers.z - CLOUD_TOWER_SPREAD - length(_pos.xz - u_skyCamera.xz);
		if (ring > 0.0)
		{
			// (A little further than the ring: the ring is no cloud, and nothing is to be carved
			// out of the air beside it.)
			_shrink.z = 1e3 + ring + CLOUD_TOWER_MARGIN;
		}
		else
		{
			// (Turned a quarter round and somewhere else in the tile: not the heaps over again.)
			vec2 uv = vec2(-warped.y, warped.x) / (CLOUD_TOWER_WIDTH * u_cloudTowers.y) + vec2(0.71, 0.13);
			vec4 ranks = texture2DLod(s_cloudRank, uv, 0.0);
			float rank = ranks.g;
			// Nearer than they stand at full size, fewer of them, and each whole or gone: by how
			// far off the tower over this point stands, the same for every point of it (by how
			// far off the point is, a tower at the edge would be cut through).
			vec2 stands = (ranks.ba - 0.5) * (CLOUD_FIELD_CENTRE * u_cloudTowers.y);
			vec2 centre = _pos.xz + vec2(stands.y, -stands.x);
			float nearer = (1.0 - smoothstep(u_cloudTowers.z, u_cloudTowers.z + CLOUD_TOWER_FADE, length(centre - u_skyCamera.xz))) * CLOUD_TOWER_NEAR;
			float ranked = max(rank * CLOUD_FIELD_GROWTH - u_cloudTowers.x + nearer, 0.0) * CLOUD_FIELD_HEAP_STEEP;
			_shrink.z = ranked;
			steep += ranked;
			if (ranked > 0.0)
			{
				_apart = min(_apart, texture2DLod(s_cloudApart, uv, 0.0).r * (CLOUD_FIELD_APART * u_cloudTowers.y));
			}
		}
	}
	_bent = steep > 0.0 ? 2.0 : varied > 0.0 ? 1.0 : 0.0;
}

// The least the cover can take off the forms over a point (cloudCover's _warp and _shrink with
// every cloud at its full size, whatever its rank, and no clearing): the forms under it are
// at least as big as the clouds really there, so a march can stride by them without working out
// what the cover does, and does that only when it comes near one.
void cloudCoverLeast(vec3 _pos, out vec2 _warp, out vec3 _shrink)
{
	vec2 xz = _pos.xz + u_cloudWind.xy;
	_warp = (texture2DLod(s_cloudWeather, xz / CLOUD_WEATHER_TILE, 0.0).ba - 0.5) * (2.0 * CLOUD_FIELD_WARP);
	float ring = u_cloudTowers.z - CLOUD_TOWER_SPREAD - length(_pos.xz - u_skyCamera.xz);
	_shrink = vec3(-u_cloudField.y, -u_cloudField.w, ring > 0.0 ? 1e3 + ring + CLOUD_TOWER_MARGIN : 0.0);
}

// How deep inside a cloud's form _pos lies (km), _above kilometres over the cloud base: positive
// inside, and outside no nearer to one than that (give or take: see CLOUD_STEP_SAFE), so a march
// can cross it in one step. The forms are the layer's cumulus, the heaps and the towers,
// whichever is the deepest there; a kind whose tops all lie below _pos doesn't count (-1000 with
// none that does: a march crosses to the next kind's top instead, cloudTopBelow). _warp and
// _shrink: cloudCover's, there or near there. _unit: the height (km) of the tallest cloud of
// that kind, and _height: how far up to it _pos is (0..1). _coarse: by the volume's smaller
// level, whose texels each average a block of the full one's: the depth that comes back is then
// no less than the real one (so still safe to stride by), and good only for knowing that a
// cloud is far.
float cloudFormUnder(vec3 _pos, float _above, vec2 _warp, vec3 _shrink, bool _coarse, out float _unit, out float _height)
{
	float lod = _coarse ? CLOUD_FIELD_COARSE : 0.0;
	float slack = _coarse ? 1.0 : 0.0;
	float thickness = u_cloudLayer.y - u_cloudLayer.x;
	float tallest = u_cloudHeaps.y;
	float highest = u_cloudTowers.y;
	_unit = thickness;
	float form = -1e3;
	if (_above > 0.0)
	{
		vec2 warped = _pos.xz + u_cloudWind.xy + _warp;
		if (u_cloudLayer.z > 0.0 && _above < thickness * CLOUD_FIELD_TOP)
		{
			vec2 uv = warped / (CLOUD_FIELD_LAYER_WIDTH * thickness);
			// (What swells them, a shrink below zero, less and less up the layer.)
			float shrink = _shrink.x < 0.0 ? _shrink.x * (1.0 - smoothstep(CLOUD_SWELL_WHOLE, CLOUD_SWELL_NONE, _above / thickness)) : _shrink.x;
			float depth = skyTexture3DLod(s_cloudField, vec3(uv.x, (_above / thickness - CLOUD_FIELD_BOTTOM) / CLOUD_FIELD_SPAN, uv.y), lod).r * CLOUD_FIELD_RANGE + CLOUD_FIELD_LOW - shrink + slack * CLOUD_FIELD_COARSE_LAYER;
			form = min(depth, CLOUD_FIELD_TOP - _above / thickness) * thickness;
		}
		if (u_cloudHeaps.x > 0.0 && _above < tallest * CLOUD_FIELD_TOP)
		{
			vec2 uv = warped / (CLOUD_FIELD_HEAP_WIDTH * tallest) + vec2(0.37, 0.59);
			float depth = skyTexture3DLod(s_cloudField, vec3(uv.x, (_above / tallest - CLOUD_FIELD_BOTTOM) / CLOUD_FIELD_SPAN, uv.y), lod).g * CLOUD_FIELD_RANGE + CLOUD_FIELD_LOW - _shrink.y + slack * CLOUD_FIELD_COARSE_HEAP;
			float heap = min(depth, CLOUD_FIELD_TOP - _above / tallest) * tallest;
			if (heap > form)
			{
				form = heap;
				_unit = tallest;
			}
		}
		if (u_cloudConvection.x > 0.0 && _above < highest * CLOUD_FIELD_TOP)
		{
			// (Inside the ring no tower stands in, the nearest is as far off as the ring.)
			float tower = 1e3 - _shrink.z;
			if (_shrink.z < 1e3)
			{
				vec2 uv = vec2(-warped.y, warped.x) / (CLOUD_TOWER_WIDTH * highest) + vec2(0.71, 0.13);
				float depth = skyTexture3DLod(s_cloudField, vec3(uv.x, (_above / highest - CLOUD_FIELD_BOTTOM) / CLOUD_FIELD_SPAN, uv.y), lod).g * CLOUD_FIELD_RANGE + CLOUD_FIELD_LOW - _shrink.z + slack * CLOUD_FIELD_COARSE_HEAP;
				tower = min(depth, CLOUD_FIELD_TOP - _above / highest) * highest;
			}
			if (tower > form)
			{
				form = tower;
				_unit = highest;
			}
		}
	}
	_height = saturate(_above / _unit);
	// The cloud base cuts them off flat.
	return min(form, _above);
}

float cloudForm(vec3 _pos, float _above, out float _unit, out float _height)
{
	vec2 warp;
	vec3 shrink;
	float bent;
	float apart;
	cloudCover(_pos, warp, shrink, bent, apart);
	return cloudFormUnder(_pos, _above, warp, shrink, false, _unit, _height);
}

// How much bigger than a heap's the lobes carved out of a cloud of this height are (a tower's
// are a kilometre across, a small cumulus's a hundred metres).
float cloudLobeScale(float _unit)
{
	return clamp(_unit * 0.5, 0.25, 2.5);
}

// How far outside a form (km) the carving can still put cloud.
float cloudReach(float _unit)
{
	return CLOUD_LOBE * cloudLobeScale(_unit) * (1.0 - CLOUD_LOBE_LEVEL) + CLOUD_BILLOW * 0.5 + CLOUD_FINE * 0.5;
}

// Density (0..1) at _pos, given its form (cloudForm): the form carved into lobes, those into
// billows or wisps, and for _fine (0..1, the march's samples near the viewer) those again.
// _depth: how deep inside the carved cloud _pos lies (km; negative outside).
float cloudDensity(vec3 _pos, float _above, float _form, float _unit, float _height, float _fine, out float _depth)
{
	vec2 xz = _pos.xz + u_cloudWind.xy;
	float scale = cloudLobeScale(_unit);
	float lobe = CLOUD_LOBE * scale;
	float rest = CLOUD_BILLOW * 0.5 + CLOUD_FINE * 0.5 * _fine;
	_depth = _form + lobe * (1.0 - CLOUD_LOBE_LEVEL);
	if (_depth + rest <= 0.0)
	{
		return 0.0;
	}
	float shape = skyTexture3DLod(s_cloudShape, vec3(xz.x, _above * 0.9 + u_cloudWind.z, xz.y) / (CLOUD_LOBE_TILE * max(scale, 0.55)), 0.0).r;
	_depth = _form + lobe * (shape - CLOUD_LOBE_LEVEL);
	if (_depth + rest <= 0.0)
	{
		return 0.0;
	}
	// Wisps toward the base, billows (cauliflower heads) up the cloud. The underside itself is
	// carved least: a cumulus is flat and smooth underneath, and from below a repeating
	// pattern on it is all there is to see.
	float billow = smoothstep(0.03, 0.3, _height);
	float under = mix(0.25, 1.0, smoothstep(0.0, 0.06 * _unit, _above));
	vec3 detailPos = vec3(xz.x, _above + u_cloudWind.z * 3.0, xz.y) / CLOUD_DETAIL_TILE;
	vec4 detail = skyTexture3DLod(s_cloudDetail, detailPos, 0.0);
	_depth += CLOUD_BILLOW * under * (mix(detail.b, detail.r, billow) - 0.5);
	if (_fine > 0.0 && _depth + CLOUD_FINE * 0.5 > 0.0)
	{
		float finest = skyTexture3DLod(s_cloudDetail, detailPos * CLOUD_FINE_SCALE + vec3(0.37, 0.11, 0.73), 0.0).g;
		_depth += CLOUD_FINE * _fine * under * (mix(1.0 - finest, finest, billow) - 0.5);
	}
	return saturate(_depth / mix(CLOUD_SOFT_BASE, CLOUD_SOFT_TOP, billow)) * mix(CLOUD_BASE_DENSITY, 1.0, saturate(_height * 2.0));
}

// The density of a stretch _length kilometres long about a point, from its form alone: how much
// of the stretch lies inside it (a long step toward a light would otherwise hit or miss a cloud
// whole, and the shade it found would be blotches).
float cloudDensityAbout(float _form, float _height, float _length)
{
	return saturate(0.5 + (_form - CLOUD_LOBE * 0.15) / max(_length, CLOUD_SOFT_TOP)) * mix(CLOUD_BASE_DENSITY, 1.0, saturate(_height * 2.0));
}

float cloudHenyeyGreenstein(float _cosTheta, float _g)
{
	float g2 = _g * _g;
	return (1.0 - g2) / (4.0 * SKY_PI * pow(max(1.0 + g2 - 2.0 * _g * _cosTheta, 1e-4), 1.5));
}

// Light scattered towards the eye after crossing optical depth _depth of cloud to reach the sample:
// Beer-Lambert plus octaves of approximate multiple scattering, each reaching deeper, less strongly
// and less directionally (Wrenninge 2013). Two phase lobes: the forward silver lining and some
// back-scattering. _facing (0..1): how squarely the cloud's surface there faces the light. Light
// that goes in is scattered until it comes out again, most of it the side it went in, so a
// cloud's skin is as bright as the light falling on each patch of it: brightest square on to the
// sun, falling away round the cloud toward its shaded side, every billow lit down one flank.
// Without that a sunlit cloud is one even white.
float cloudLightScattering(float _depth, float _cosTheta, float _facing)
{
	float scattering = 0.0;
	float attenuation = 1.0;
	float contribution = 1.0;
	float eccentricity = 1.0;
	float lit = mix(CLOUD_FACING_LEAST, 1.0, _facing * _facing);
	for (int i = 0; i < 4; ++i)
	{
		float phase = mix(cloudHenyeyGreenstein(_cosTheta, -0.3 * eccentricity), cloudHenyeyGreenstein(_cosTheta, 0.8 * eccentricity), 0.6);
		if (i == 0)
		{
			// The silver lining: a much narrower lobe on light scattered once, which only the thin
			// edge of a cloud in front of the sun lets through.
			phase += CLOUD_SILVER_LINING * cloudHenyeyGreenstein(_cosTheta, 0.95);
		}
		scattering += contribution * phase * exp(-_depth * attenuation) * (i == 0 ? 1.0 : lit);
		attenuation *= 0.45;
		contribution *= 0.7;
		eccentricity *= 0.5;
	}
	return scattering * u_skyScattering.y;
}

// Optical depth of cloud between _pos and the light: samples spaced further apart as they go,
// the first ones carved as the eye sees the cloud (so its billows shade one another), the far
// ones the forms alone. _depthAt: the carved depth at _pos (cloudDensity); _warp and _shrink:
// the cover there (cloudCover); _facing: how squarely the surface there faces the light (0 away
// .. 1 square on), from how fast the depth falls toward it.
float cloudLightDepth(vec3 _pos, vec3 _lightDir, float _samples, float _fine, float _depthAt, vec2 _warp, vec3 _shrink, out float _facing)
{
	float stepLength = mix(CLOUD_LIGHT_STEP, CLOUD_LIGHT_NEAR, _fine);
	float shell = cloudShellDepth();
	float depth = 0.0;
	float travelled = 0.0;
	_facing = 1.0;
	for (int i = 0; i < CLOUD_MOST_LIGHT_STEPS; ++i)
	{
		if (float(i) >= _samples)
		{
			break;
		}
		vec3 pos = _pos + _lightDir * (travelled + stepLength * 0.5);
		float above = cloudAbove(pos);
		if (above < 0.0 || above > shell)
		{
			break;
		}
		float unit;
		float height;
		float form = cloudFormUnder(pos, above, _warp, _shrink, false, unit, height);
		if (float(i) < u_cloudQuality.z)
		{
			float carved;
			depth += cloudDensity(pos, above, form, unit, height, _fine, carved) * stepLength;
			if (i == 0)
			{
				_facing = saturate(0.5 + 0.5 * (_depthAt - carved) / (stepLength * 0.5));
			}
		}
		else
		{
			depth += cloudDensityAbout(form, height, stepLength) * stepLength;
		}
		// (No light gets through that much cloud: the rest of the way makes no difference.)
		if (depth * u_cloudLayer.w > 10.0)
		{
			break;
		}
		travelled += stepLength;
		stepLength *= u_cloudQuality.w;
	}
	return depth * u_cloudLayer.w;
}

// Where a ray crosses the shell the clouds are in (the layer, and the heaps standing over it);
// false when it misses it or the ground is in the way.
bool cloudSegment(vec3 _origin, vec3 _dir, out float _start, out float _end)
{
	float baseRadius = SKY_BOTTOM_RADIUS + u_cloudLayer.x;
	float topRadius = baseRadius + cloudShellDepth();
	float r = length(_origin);
	float tBase = skyRaySphere(_origin, _dir, baseRadius);
	float tTop = skyRaySphere(_origin, _dir, topRadius);
	_start = 0.0;
	_end = 0.0;
	if (r < baseRadius)
	{
		if (skyRaySphere(_origin, _dir, SKY_BOTTOM_RADIUS) >= 0.0)
		{
			return false;
		}
		_start = tBase;
		_end = tTop;
	}
	else if (r > topRadius)
	{
		if (tTop < 0.0)
		{
			return false;
		}
		_start = tTop;
		if (tBase >= 0.0)
		{
			_end = tBase;
		}
		else
		{
			// Through the top of the shell and out again.
			float b = dot(_origin, _dir);
			_end = -b + sqrt(max(b * b - dot(_origin, _origin) + topRadius * topRadius, 0.0));
		}
	}
	else
	{
		_end = tBase >= 0.0 ? tBase : tTop;
	}
	return _end > _start;
}

// The light a cloud sample scatters towards the eye from the sun and the moon, given the optical
// depth of cloud between it and each (x the sun's, y the moon's) and how squarely it faces each.
vec3 cloudDirectLight(vec3 _pos, vec2 _depth, vec2 _facing, float _cosSun, float _cosMoon, bool _moonLit)
{
	vec3 light = u_skySunColor.rgb * skySolarVisibility(_pos) * skyLightTransmittance(_pos, u_skySun.xyz, u_skySun.w)
		* cloudLightScattering(_depth.x, _cosSun, _facing.x);
	if (_moonLit)
	{
		light += u_skyMoonColor.rgb * skyLightTransmittance(_pos, u_skyMoon.xyz, u_skyMoon.w)
			* cloudLightScattering(_depth.y, _cosMoon, _facing.y);
	}
	return light;
}

// Whether the moon's light on the clouds is worth marching towards: not next to a sun a hundred
// times brighter where the viewer is (a daytime moon cost every sample a second light march).
bool cloudMoonLit(vec3 _origin)
{
	float moon = dot(u_skyMoonColor.rgb * skyLightTransmittance(_origin, u_skyMoon.xyz, u_skyMoon.w), vec3_splat(1.0));
	float sun = dot(u_skySunColor.rgb * skySolarVisibility(_origin) * skyLightTransmittance(_origin, u_skySun.xyz, u_skySun.w), vec3_splat(1.0));
	return dot(u_skyMoonColor.rgb, vec3_splat(1.0)) > 0.0 && moon > sun * 0.01;
}

// Far clouds stand in the air between them and the viewer: it takes some of their light on the
// way (the blue first, so far clouds warm), and scatters the sky's own into the line of sight
// (so they pale toward the sky behind them). _haze scales how much air there is. The cloud stays
// as opaque as it is, so what lies beyond the atmosphere (the sun, the moon and the stars)
// doesn't show through it. The march stops once almost nothing gets through: that cloud is
// opaque, and the light its last sliver would have scattered is like what came before. Otherwise
// the 1% left over lets the moon and stars, far brighter than moonlit cloud, show through the
// thickest cloud.
vec4 cloudFinish(vec3 _dir, vec3 _luminance, float _transmittance, float _distance, float _haze)
{
	if (_transmittance < 0.01)
	{
		_luminance /= 1.0 - _transmittance;
		_transmittance = 0.0;
	}
	// The air along the way, as thick as it is halfway there.
	float r = skyCameraRadius();
	float mu = _dir.y;
	float midway = _distance * 0.5;
	float altitude = sqrt(max(r * r + midway * midway + 2.0 * r * midway * mu, 0.0)) - SKY_BOTTOM_RADIUS;
	vec3 rayleigh;
	vec3 mie;
	vec3 extinction;
	skyMedium(altitude, rayleigh, mie, extinction);
	vec3 through = exp(-extinction * (_distance * _haze));
	// What the air scatters in: the sky that way is all of it, from here to the edge of the air
	// (toward the horizon's, for a cloud below it), and this much of that lies in front.
	float horizon = -sqrt(max(1.0 - (SKY_BOTTOM_RADIUS / r) * (SKY_BOTTOM_RADIUS / r), 0.0));
	vec3 skyDir = normalize(vec3(_dir.x, max(_dir.y, horizon + 0.02), _dir.z));
	vec3 whole = skyTransmittance(r, skyDir.y);
	vec3 share = saturate((vec3_splat(1.0) - through) / max(vec3_splat(1.0) - whole, vec3_splat(0.05)));
	vec3 haze = (skyViewLuminance(skyDir) + skyNightGlow(skyDir)) * share * (1.0 - _transmittance);
	return vec4(_luminance * through + haze, _transmittance);
}

// The layer and the heaps along a ray (see cloudMarch); _distance where along the ray they are, on
// average.
vec4 cloudLayerMarch(vec3 _origin, vec3 _dir, float _jitter, vec3 _skyAbove, vec3 _groundBelow, out float _distance)
{
	_distance = 1e6;
	float start;
	float end;
	if ((u_cloudLayer.z <= 0.0 && u_cloudHeaps.x <= 0.0 && u_cloudConvection.x <= 0.0) || !cloudSegment(_origin, _dir, start, end))
	{
		return vec4(0.0, 0.0, 0.0, 1.0);
	}
	end = min(end, start + u_cloudMarch.z);

	vec3 sunDir = u_skySun.xyz;
	vec3 moonDir = u_skyMoon.xyz;
	bool moonLit = cloudMoonLit(_origin);
	float cosSun = dot(_dir, sunDir);
	float cosMoon = dot(_dir, moonDir);

	// Clear air is crossed in steps as long as the nearest cloud form is far (the forms hold
	// their own distances). From where the carving may begin the march goes in fine steps: a
	// few metres near the viewer, a couple of pixels further off, which is what resolves the
	// billows on a cloud's surface and the soft skin its shading comes from. Behind cloud that
	// hides most of what follows the steps lengthen again.
	float steps = u_cloudMarch.x;
	float stepScale = CLOUD_FULL_STEPS / min(steps, CLOUD_FULL_STEPS) * u_cloudQuality.x;
	float lightSteps = u_cloudMarch.y;
	float shell = cloudShellDepth();
	float thickness = u_cloudLayer.y - u_cloudLayer.x;
	float t = start + cloudStep(start, stepScale) * _jitter;
	vec3 luminance = vec3_splat(0.0);
	float transmittance = 1.0;
	float distanceSum = 0.0;
	float distanceWeight = 0.0;
	vec3 lastLight = vec3_splat(0.0);
	bool lightKept = false;
	float trusted = 0.0;    // the last stride's length, if it was taken on trust
	float creep = 0.0;      // how far the ray still goes in fine steps, having gone back
	for (int i = 0; i < CLOUD_MOST_STEPS; ++i)
	{
		if (float(i) >= steps || t >= end || transmittance < 0.01)
		{
			break;
		}
		vec3 pos = _origin + _dir * t;
		float above = cloudAbove(pos);
		float unit;
		float height;
		vec2 warp;
		vec3 shrink;
		// (A swollen layer's distances are bent everywhere: see cloudCover.)
		float bent = u_cloudLayer.z > 0.0 && u_cloudField.y > 0.0 ? 1.0 : 0.0;
		// By the forms at their full size and the volume's small level first: only where those
		// can't say the air is clear, what the cover leaves of them, and the full volume.
		float apart = 1e3;
		cloudCoverLeast(pos, warp, shrink);
		float form = cloudFormUnder(pos, above, warp, shrink, true, unit, height);
		if (-form - cloudReach(unit) <= 0.0)
		{
			cloudCover(pos, warp, shrink, bent, apart);
			form = cloudFormUnder(pos, above, warp, shrink, true, unit, height);
			if (-form - cloudReach(unit) <= 0.0)
			{
				form = cloudFormUnder(pos, above, warp, shrink, false, unit, height);
			}
		}
		float fineStep = cloudStep(t, stepScale);
		float clear = -form - cloudReach(unit);
		if (clear > 0.0)
		{
			// (The far-off steps: only where the layer's clouds are the nearest.)
			float least = unit <= thickness ? fineStep * (1.0 + t / CLOUD_STEP_FAR) : fineStep;
			float stride = clear * ((bent > 0.5 ? CLOUD_STEP_SAFE : CLOUD_STEP_STRAIGHT) + 0.1 * _jitter);
			// Over the ground of a heap or a tower that is shrunk or gone: no further than
			// that ground goes (less what the next one's carving reaches over it; and never
			// creeping up to its edge). By its form's own distance, kilometres with the cloud
			// gone, a ray crossed the cloud next to it in one step or didn't, as its jitter
			// fell: a cloud hatched with holes beside every one that wasn't there.
			// A stride that close to the ground's edge is taken on trust: if it lands in the
			// next cloud, the ray goes back and comes up to it in fine steps (below).
			float within = apart - CLOUD_STEP_REACH;
			float edge = fineStep * CLOUD_STEP_EDGE;
			stride = max(min(stride, max(within, edge)), least);
			bool onTrust = stride > within;
			if (creep > 0.0)
			{
				stride = min(stride, fineStep);
				creep -= stride;
				onTrust = false;
			}
			// Over every cloud of a kind: no further than to that kind's tops (and with nothing
			// nearer than those, all the way to them).
			float below = cloudTopBelow(above);
			float rise = dot(_dir, pos) / length(pos);
			if (below >= 0.0 && rise < -1e-4)
			{
				stride = min(stride, (above - below) / -rise + fineStep * (0.25 + 0.5 * _jitter));
			}
			trusted = onTrust ? stride : 0.0;
			t += stride;
			continue;
		}
		if (trusted > 0.0)
		{
			// Come into a cloud by a stride taken on trust: its skin lies somewhere in that
			// stride. Back, and up to it in fine steps.
			t -= trusted;
			creep = trusted;
			trusted = 0.0;
			continue;
		}
		// (The last of the budget in longer steps, so a ray along a cloud's skin gets somewhere.)
		float dt = fineStep * (1.0 + CLOUD_STEP_OPAQUE * (1.0 - transmittance)) * (1.0 + 0.04 * max(float(i) - steps * 0.5, 0.0));
		float fineDetail = saturate(1.0 - t / u_cloudQuality.y);
		float carved;
		float density = cloudDensity(pos, above, form, unit, height, fineDetail, carved);
		if (density > 0.0)
		{
			float extinction = density * u_cloudLayer.w;
			float samples = transmittance > 0.3 ? lightSteps : ceil(lightSteps * 0.5);
			// Behind cloud that hides half of it a sample is lit as the one before it was, every
			// other time: what differs between them can no longer be seen.
			vec3 light = lastLight;
			if (lightKept && transmittance < 0.5)
			{
				lightKept = false;
			}
			else
			{
				vec2 lightDepth = vec2_splat(0.0);
				vec2 facing = vec2_splat(1.0);
				lightDepth.x = cloudLightDepth(pos, sunDir, samples, fineDetail, carved, warp, shrink, facing.x);
				if (moonLit)
				{
					lightDepth.y = cloudLightDepth(pos, moonDir, samples, fineDetail, carved, warp, shrink, facing.y);
				}
				light = cloudDirectLight(pos, lightDepth, facing, cosSun, cosMoon, moonLit);
				lastLight = light;
				lightKept = true;
			}
			// The sky lights what it can see: the skin of a cloud, its upper reaches most (the
			// cloud above hides part of it from the lower ones), and the ground the undersides.
			float open = exp(-max(carved, 0.0) * u_cloudLayer.w * CLOUD_AMBIENT_DEPTH);
			float up = saturate(above / shell);
			vec3 source = light + _skyAbove * (mix(0.35, 1.0, height) * mix(0.15, 1.0, open)) + _groundBelow * ((1.0 - up) * mix(0.3, 1.0, open));
			float stepTransmittance = exp(-extinction * dt);
			float absorbed = transmittance * (1.0 - stepTransmittance);
			luminance += source * absorbed;
			distanceSum += t * absorbed;
			distanceWeight += absorbed;
			transmittance *= stepTransmittance;
		}
		else
		{
			// No cloud here though a form is near: on by how far outside the carved cloud the
			// sample lies, as far as that is known (it is no distance, so by a share of it).
			dt = max(dt, -(carved + CLOUD_BILLOW * 0.5 + CLOUD_FINE * 0.5) * CLOUD_STEP_CARVED);
		}
		t += dt;
	}
	_distance = distanceWeight > 0.0 ? distanceSum / distanceWeight : end;
	return cloudFinish(_dir, luminance, transmittance, _distance, u_cloudMarch.w);
}

// The high deck where a ray crosses its altitude: a sheet with no depth, lit from whichever side
// the sun is on. Patches of it (the weather map again, read in the wind's frame) are fibres drawn
// out along the wind, others ripples of small cells; _distance is how far along the ray it lies.
vec4 cloudHighDeck(vec3 _origin, vec3 _dir, vec3 _skyAbove, out float _distance)
{
	_distance = 1e6;
	float amount = u_cloudHeaps.z;
	float radius = SKY_BOTTOM_RADIUS + u_cloudHeaps.w;
	float b = dot(_origin, _dir);
	float discriminant = b * b - dot(_origin, _origin) + radius * radius;
	if (amount <= 0.0 || discriminant <= 0.0)
	{
		return vec4(0.0, 0.0, 0.0, 1.0);
	}
	float t = -b - sqrt(discriminant);
	if (length(_origin) < radius)
	{
		// From below: where the ray leaves the deck's sphere, unless the ground is in the way.
		if (skyRaySphere(_origin, _dir, SKY_BOTTOM_RADIUS) >= 0.0)
		{
			return vec4(0.0, 0.0, 0.0, 1.0);
		}
		t = -b + sqrt(discriminant);
	}
	if (t <= 0.0 || t > CLOUD_HIGH_REACH)
	{
		return vec4(0.0, 0.0, 0.0, 1.0);
	}
	vec3 pos = _origin + _dir * t;
	vec2 downwind = vec2(sin(u_cloudConvection.y), cos(u_cloudConvection.y));
	// (The wind up there is faster.)
	vec2 xz = pos.xz + u_cloudWind.xy * 2.0;
	vec2 p = vec2(xz.x * downwind.y - xz.y * downwind.x, dot(xz, downwind));
	vec4 broad = texture2DLod(s_cloudWeather, p / 95.0 + vec2(0.43, 0.17), 0.0);
	float sheet = smoothstep(1.0 - amount * 1.2, 1.5 - amount * 1.2, broad.r);
	if (sheet <= 0.0)
	{
		return vec4(0.0, 0.0, 0.0, 1.0);
	}
	// Cirrus: the picture's fibres (its +x lies along the wind) at three sizes, bands of them
	// kilometres wide down to hairs.
	vec2 along = vec2(p.y, p.x);
	float bands = texture2DLod(s_cloudHigh, along / CLOUD_HIGH_TILE, 0.0).r;
	float fibres = texture2DLod(s_cloudHigh, along / (CLOUD_HIGH_TILE * 0.37) + vec2(0.31, 0.57), 0.0).r;
	float hair = texture2DLod(s_cloudHigh, along / (CLOUD_HIGH_TILE * 0.13) + vec2(0.73, 0.19), 0.0).r;
	// How much ice is in the way (an optical depth): the broad bands, with the finer fibres
	// and the hairs each taking their share out of them. Multiplied, not added up and cut off
	// at a level: the deck then thins away to nothing along every fibre, most of it is thin
	// enough to see the sky through, and its thick middles still show their grain (a sum cut
	// off at a level is a white shape with a frayed edge).
	float grain = bands * (CLOUD_HIGH_FIBRE + (1.0 - CLOUD_HIGH_FIBRE) * fibres) * (CLOUD_HIGH_HAIR + (1.0 - CLOUD_HIGH_HAIR) * hair);
	float thick = grain * grain * sheet * (0.35 + 0.65 * amount) * CLOUD_HIGH_DEPTH;
	if (thick <= 0.002)
	{
		return vec4(0.0, 0.0, 0.0, 1.0);
	}
	// Seen at a slant there is more of it in the way.
	float up = dot(_dir, pos) / length(pos);
	float alpha = (1.0 - exp(-thick / max(abs(up), 0.3))) * CLOUD_HIGH_OPACITY;
	thick = saturate(thick * 0.5);

	// Thin ice cloud: mostly light scattered once, forward, so it glares round the sun, with a
	// level share scattered more than once. Up there it is lit well before the ground's sunrise.
	// From the side the light doesn't come from, its thick parts are the darker ones: grey
	// middles in bright edges.
	float cosSun = dot(_dir, u_skySun.xyz);
	float phase = mix(cloudHenyeyGreenstein(cosSun, -0.2), cloudHenyeyGreenstein(cosSun, 0.6), 0.6) + CLOUD_HIGH_GLOW;
	float sunThrough = up * u_skySun.y > 0.0 ? mix(1.0, 0.65, thick) : 1.0;
	vec3 light = u_skySunColor.rgb * skySolarVisibility(pos) * skyLightTransmittance(pos, u_skySun.xyz, u_skySun.w) * (phase * sunThrough);
	if (cloudMoonLit(_origin))
	{
		float cosMoon = dot(_dir, u_skyMoon.xyz);
		float moonThrough = up * u_skyMoon.y > 0.0 ? mix(1.0, 0.65, thick) : 1.0;
		light += u_skyMoonColor.rgb * skyLightTransmittance(pos, u_skyMoon.xyz, u_skyMoon.w)
			* ((mix(cloudHenyeyGreenstein(cosMoon, -0.2), cloudHenyeyGreenstein(cosMoon, 0.6), 0.6) + CLOUD_HIGH_GLOW) * moonThrough);
	}
	_distance = t;
	// It lies above most of the haze, so it holds out against it far longer than low cloud.
	return cloudFinish(_dir, (light * u_skyScattering.y + _skyAbove * 0.6) * alpha, 1.0 - alpha, t, u_cloudMarch.w * 0.5);
}

// Clouds along a ray: rgb light scattered towards the camera (and the haze in front of far clouds),
// a transmittance, so the sky composites as sky * a + rgb. _jitter (0..1) offsets the samples so
// successive frames integrate different points. The layer with its heaps, the towers and the high
// deck are worked out apart and laid one over the other, the nearer in front. _distance: how far
// along the ray the nearest of them lies (1e6: none), for following it from frame to frame.
vec4 cloudMarch(vec3 _origin, vec3 _dir, float _jitter, out float _distance)
{
	vec3 sunDir = u_skySun.xyz;
	vec3 moonDir = u_skyMoon.xyz;
	bool moonLit = cloudMoonLit(_origin);

	// Ambient: the sky above (zenith and around the horizon) and light bounced off the ground below.
	vec3 skyAbove = skyViewLuminance(vec3(0.0, 1.0, 0.0)) * 0.5
		+ (skyViewLuminance(normalize(vec3(sunDir.x, 0.3, sunDir.z))) + skyViewLuminance(normalize(vec3(-sunDir.x, 0.3, -sunDir.z)))) * 0.25;
	vec3 groundIrradiance = u_skySunColor.rgb * skySolarVisibility(_origin) * skyTransmittance(SKY_BOTTOM_RADIUS + 0.01, sunDir.y) * (saturate(sunDir.y) * u_skyGround.w) + skyAbove * SKY_PI;
	if (moonLit)
	{
		groundIrradiance += u_skyMoonColor.rgb * skyTransmittance(SKY_BOTTOM_RADIUS + 0.01, moonDir.y) * saturate(moonDir.y);
	}
	// (Half: the ground fills the hemisphere under a sample, the sky the one over it.)
	vec3 groundBelow = groundIrradiance * u_skyGround.rgb * (0.5 / SKY_PI);
	// What lights a cloud's shaded side is the sky on that side: overhead and away from the sun
	// (toward it the haze glows warm, and that light falls on the side the sun lights anyway).
	skyAbove = (skyViewLuminance(vec3(0.0, 1.0, 0.0)) + skyViewLuminance(normalize(vec3(-sunDir.x, 0.3, -sunDir.z)))) * (0.4 * u_cloudWind.w);
	groundBelow *= u_cloudWind.w;

	float layerDistance;
	vec4 clouds = cloudLayerMarch(_origin, _dir, _jitter, skyAbove, groundBelow, layerDistance);
	_distance = clouds.a < 0.995 ? layerDistance : 1e6;
	if (u_cloudHeaps.z > 0.0)
	{
		float highDistance;
		vec4 high = cloudHighDeck(_origin, _dir, skyAbove, highDistance);
		if (high.a < 1.0)
		{
			clouds = highDistance < _distance
				? vec4(high.rgb + clouds.rgb * high.a, high.a * clouds.a)
				: vec4(clouds.rgb + high.rgb * clouds.a, clouds.a * high.a);
			_distance = min(_distance, highDistance);
		}
	}
	return clouds;
}

#endif // __CLOUDS_SH__
