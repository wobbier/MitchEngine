$input a_position, a_normal, a_texcoord0, a_tangent, a_bitangent, a_indices, a_weight, i_data0, i_data1, i_data2, i_data3
$output v_worldPos, v_normal, v_tangent, v_bitangent, v_texcoord0, v_viewPos, v_affine

// Skinned PBR vertex shader (Standard.vert plus the bone palette); pairs with Standard.frag.
#include "Common.sh"
#include "Era.sh"
#include "Stretch.sh"
#include "Skinning.sh"

void main()
{
	mat4 model = mul(mtxFromCols(i_data0, i_data1, i_data2, i_data3), skinMatrix(a_indices, a_weight));
	vec4 worldPos = mul(model, vec4(a_position, 1.0));
	// The material's stretch (Stretch.sh): off, the position and the vectors below are untouched.
	vec2 stretched;
	worldPos.xyz = stretchPoint(worldPos.xyz, stretched);
	gl_Position = eraSnapVertex(stretchDepth(mul(u_viewProj, worldPos), worldPos.xyz));

	mat3 normalMatrix = cofactor(model);
	v_normal = stretchNormal(mul(normalMatrix, a_normal), stretched);
	v_tangent = stretchTangent(mul(model, vec4(a_tangent, 0.0)).xyz, stretched);
	v_bitangent = stretchTangent(mul(model, vec4(a_bitangent, 0.0)).xyz, stretched);
	v_worldPos = worldPos.xyz;
	v_viewPos = mul(u_view, worldPos);
	v_texcoord0 = a_texcoord0;
	// Affine mapping (u_eraParams.y): uv * w and w, so uv / w after interpolation is screen-linear.
	v_affine = vec3(a_texcoord0 * gl_Position.w, gl_Position.w);
}
