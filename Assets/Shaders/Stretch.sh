#ifndef STRETCH_SH
#define STRETCH_SH

// StandardMaterial's stretch: the surface drawn out along a line and thinned across it, more
// toward one end (a body falling at a great mass). World space, per material:
//   u_stretch[0]: xyz the centre it is stretched about, w the amount (0 = off)
//   u_stretch[1]: xyz the unit axis toward what draws it out, w the gradient per metre
//   u_stretch[2]: x how much it thins as it lengthens, y this draw's colour strand's distance off
//                 the surface's own line (metres, signed; 0 = not split), z the strands' turns
//                 round that line per metre, w how far it is gathered (0..1)
//   u_stretch[3]: xyz the point it is gathered at, w this draw's depth nudge toward the eye (m)
//   u_stretch[4]: x how far ahead of the centre, unstretched, the part is that lands on that
//                 point, y how far ahead of the centre (behind it: negative) the gather starts,
//                 z the swirl: turns round the line through that point on the way in, w how
//                 many times as far what is past that point runs on from it (1: as stretched)
// The same map as Moonlight::VertexStretch (Graphics/VertexStretch.h), which the engine culls
// by: keep the two the same.
uniform vec4 u_stretch[5];

// How far ahead of the centre the stretch puts what was _s metres ahead of it.
float stretchAlong(float _s)
{
	float amount = u_stretch[0].w;
	float gradient = u_stretch[1].w;
	float held = clamp(_s, -8.0, 8.0);
	float e = exp(gradient * held);
	float h = _s;
	if (abs(gradient) > 0.0001)
	{
		h = (e - 1.0) / gradient + (_s - held) * e;
	}
	return _s + amount * h;
}

// The stretched world position. _scale: how much longer (x) and thinner (y) the surface is there.
vec3 stretchPoint(vec3 _world, out vec2 _scale)
{
	_scale = vec2(1.0, 1.0);
	float amount = u_stretch[0].w;
	if (amount <= 0.0)
	{
		return _world;
	}
	vec3 axis = u_stretch[1].xyz;
	float gradient = u_stretch[1].w;
	vec3 rel = _world - u_stretch[0].xyz;
	float s = dot(rel, axis);
	vec3 across = rel - axis * s;
	float held = clamp(s, -8.0, 8.0);
	float longer = 1.0 + amount * exp(gradient * held);
	float thin = pow(longer, -u_stretch[2].x);
	_scale = vec2(longer, thin);
	float along = stretchAlong(s);
	across *= thin;
	// The gather: the surface's own line (the axis, from where the gather starts) closes on
	// the straight line from there to the gather point, the part that is the reach ahead
	// landing on the point itself (what is further ahead goes on from the point along the axis),
	// quickly at first and running in along the line at the end. What is across the line keeps
	// its width, so a thread is as thick where it arrives. Swirled, where that leaves it is
	// turned about the line through the point along the axis, further the nearer the point: the
	// way in is a spiral closing on that line.
	vec3 spine = axis * along;
	float closed = 0.0;
	float gathered = u_stretch[2].w;
	if (gathered > 0.0)
	{
		float reach = stretchAlong(u_stretch[4].x);
		float from = stretchAlong(u_stretch[4].y);
		if (reach - from > 0.0001)
		{
			float u = clamp((along - from) / (reach - from), 0.0, 1.0);
			vec3 start = axis * from;
			vec3 meet = u_stretch[3].xyz - u_stretch[0].xyz;
			vec3 target = start + (meet - start) * u + axis * (max(along - reach, 0.0) * u_stretch[4].w);
			closed = gathered * (1.0 - (1.0 - u) * (1.0 - u));
			spine = mix(spine, target, closed);
			float wind = 6.2831853 * u_stretch[4].z * gathered * u;
			if (wind != 0.0)
			{
				vec3 off = spine - meet;
				vec3 back = axis * dot(off, axis);
				vec3 wide = off - back;
				spine = meet + back + wide * cos(wind) + cross(axis, wide) * sin(wind);
			}
		}
	}
	// The split: this colour's strand stands off the surface's own line, more the more it is
	// drawn out, and turns round it on the way; the gather closes the strands as it goes.
	float strand = u_stretch[2].y;
	if (strand != 0.0)
	{
		vec3 pick = abs(axis.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
		vec3 side = normalize(cross(axis, pick));
		vec3 over = cross(axis, side);
		float turn = 6.2831853 * u_stretch[2].z * along;
		across += (side * cos(turn) + over * sin(turn)) * (strand * (1.0 - 1.0 / longer) * (1.0 - closed));
	}
	return u_stretch[0].xyz + spine + across;
}

// A clip-space position with this draw's depth nudge: the depth of a point that much nearer the
// eye, the place on screen unchanged (the split's later strands, so that each lies on the one
// before where they overlap instead of fighting it for depth).
vec4 stretchDepth(vec4 _clip, vec3 _world)
{
	float nudge = u_stretch[3].w;
	if (nudge <= 0.0 || u_stretch[0].w <= 0.0)
	{
		return _clip;
	}
	vec3 eye = mul(u_invView, vec4(0.0, 0.0, 0.0, 1.0)).xyz;
	vec3 toEye = eye - _world;
	float away = length(toEye);
	vec4 nearer = mul(u_viewProj, vec4(_world + toEye * (min(nudge, away * 0.5) / max(away, 0.0001)), 1.0));
	if (nearer.w > 0.0001 && _clip.w > 0.0001)
	{
		_clip.z = nearer.z / nearer.w * _clip.w;
	}
	return _clip;
}

// A normal on the stretched surface (not normalized).
vec3 stretchNormal(vec3 _normal, vec2 _scale)
{
	vec3 axis = u_stretch[1].xyz;
	float along = dot(_normal, axis);
	return axis * (along / _scale.x) + (_normal - axis * along) / _scale.y;
}

// A tangent on the stretched surface (not normalized).
vec3 stretchTangent(vec3 _tangent, vec2 _scale)
{
	vec3 axis = u_stretch[1].xyz;
	float along = dot(_tangent, axis);
	return axis * (along * _scale.x) + (_tangent - axis * along) * _scale.y;
}

#endif // STRETCH_SH
