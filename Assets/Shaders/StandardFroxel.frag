$input v_worldPos, v_normal, v_tangent, v_bitangent, v_texcoord0, v_viewPos, v_affine

// Standard.frag for transparent draws while the camera's froxel fog volume is valid (ME-395): the
// fog in front of the surface comes from the volume, so light shafts show in front of it. Drawn by
// the renderer only for stock Standard materials without a separate roughness map, whose stage (7)
// it takes for the volume.
#define FOG_FROXEL_STAGE 7
#define STANDARD_NO_ROUGHNESS_MAP
#include "StandardMain.sh"
