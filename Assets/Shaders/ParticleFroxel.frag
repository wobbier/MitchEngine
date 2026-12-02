$input v_texcoord0, v_color0, v_viewPos, v_worldPos, v_particleData, v_particleVelocity

// Particle.frag while the camera's froxel fog volume is valid (ME-395): the fog in front of each
// particle comes from the volume (stage 2), so light shafts show in front of it.
#define FOG_FROXEL_STAGE 2
#include "ParticleMain.sh"
