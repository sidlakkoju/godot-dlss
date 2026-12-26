/**************************************************************************/
/*  jolt_concave_polygon_shape_3d.cpp                                     */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#include "jolt_concave_polygon_shape_3d.h"

#include "../jolt_project_settings.h"
#include "../misc/jolt_type_conversions.h"

#include <Jolt/Physics/Collision/Shape/MeshShape.h>

// Large terrain meshes often reuse exactly the same vertex at each point of a grid.
// Use the grid only to find candidates. Never quantize the coordinates sent to Jolt.
static bool try_index_grid(const Vector3 *p_faces, int p_face_count, const AABB &p_bounds, JPH::VertexList &r_vertices, JPH::IndexedTriangleList &r_triangles) {
#if !defined(JOLT_INDEX_CONCAVE_GRIDS) || defined(REAL_T_IS_DOUBLE) || defined(__FAST_MATH__) || defined(_M_FP_FAST) || (defined(__FINITE_MATH_ONLY__) && __FINITE_MATH_ONLY__)
	return false;
#else
	if (p_face_count < 1024 || !p_bounds.is_finite() || p_bounds.size.x <= 0 || p_bounds.size.z <= 0) {
		return false;
	}

	// Try a power-of-two spacing. Budget at most one lookup per input vertex and 16 MiB.
	const int max_cells = MIN(p_face_count * 3, 1 << 22);
	double scale = 1024.0;
	while ((p_bounds.size.x * scale + 2) * (p_bounds.size.z * scale + 2) > max_cells) {
		scale *= 0.5;
	}
	const int width = int(p_bounds.size.x * scale + 1.5);
	const int depth = int(p_bounds.size.z * scale + 1.5);

	// Reject points near cell boundaries. Different cells are separated by at least
	// about 0.75 / 1024 on one axis, well beyond Indexify's 1e-4 weld distance.
	auto cell_for = [&](const Vector3 &p_point) -> int {
		const double x = (double(p_point.x) - p_bounds.position.x) * scale;
		const double z = (double(p_point.z) - p_bounds.position.z) * scale;
		if (!(x >= 0 && x < width - 0.5 && z >= 0 && z < depth - 0.5) || !Math::is_finite(p_point.y)) {
			return -1;
		}
		const int ix = int(x + 0.5);
		const int iz = int(z + 0.5);
		if (Math::abs(x - ix) > 0.125 || Math::abs(z - iz) > 0.125) {
			return -1;
		}
		return iz * width + ix;
	};

	// Check both ends before allocating. A mesh can have non-grid details appended.
	for (int i = 0; i < 3; ++i) {
		if (cell_for(p_faces[i]) < 0 || cell_for(p_faces[p_face_count * 3 - 1 - i]) < 0) {
			return false;
		}
	}

	JPH::Array<uint32_t> cells(width * depth, UINT32_MAX);
	r_vertices.reserve(cells.size());
	r_triangles.reserve(p_face_count);
	for (int i = 0; i < p_face_count; ++i) {
		uint32_t indices[3];
		for (int j = 0; j < 3; ++j) {
			// Match the winding reversal and first-use order of the ordinary path.
			const Vector3 &point = p_faces[3 * i + 2 - j];
			const int cell = cell_for(point);
			if (cell < 0) {
				return false;
			}

			const JPH::Float3 vertex(point.x, point.y, point.z);
			uint32_t &index = cells[cell];
			if (index == UINT32_MAX) {
				index = (uint32_t)r_vertices.size();
				r_vertices.push_back(vertex);
			} else if (memcmp(&vertex, &r_vertices[index], sizeof(vertex)) != 0) {
				return false;
			}
			indices[j] = index;
		}
		const JPH::IndexedTriangle triangle(indices[0], indices[1], indices[2], 0, i);
		if (triangle.IsDegenerate(r_vertices)) {
			return false;
		}
		r_triangles.push_back(triangle);
	}
	return true;
#endif
}

static JPH::MeshShapeSettings make_mesh_settings(const Vector3 *p_faces, int p_face_count, const AABB &p_bounds) {
	{
		JPH::VertexList vertices;
		JPH::IndexedTriangleList triangles;
		if (try_index_grid(p_faces, p_face_count, p_bounds, vertices, triangles)) {
			return JPH::MeshShapeSettings(std::move(vertices), std::move(triangles));
		}
	}

	JPH::TriangleList jolt_faces;
	jolt_faces.reserve((size_t)p_face_count);

	const Vector3 *faces_end = p_faces + p_face_count * 3;
	JPH::uint32 triangle_index = 0;

	for (const Vector3 *vertex = p_faces; vertex != faces_end; vertex += 3) {
		const Vector3 *v0 = vertex + 0;
		const Vector3 *v1 = vertex + 1;
		const Vector3 *v2 = vertex + 2;

		// Jolt uses a different winding order, so we swizzle the vertices to account for that.
		jolt_faces.emplace_back(
				JPH::Float3((float)v2->x, (float)v2->y, (float)v2->z),
				JPH::Float3((float)v1->x, (float)v1->y, (float)v1->z),
				JPH::Float3((float)v0->x, (float)v0->y, (float)v0->z),
				0,
				triangle_index++);
	}

	return JPH::MeshShapeSettings(jolt_faces);
}

JPH::ShapeRefC JoltConcavePolygonShape3D::_build() const {
	const int vertex_count = (int)faces.size();
	const int face_count = vertex_count / 3;
	const int excess_vertex_count = vertex_count % 3;

	if (unlikely(vertex_count == 0)) {
		return nullptr;
	}

	ERR_FAIL_COND_V_MSG(vertex_count < 3, nullptr, vformat("Failed to build Jolt Physics concave polygon shape with %s. It must have a vertex count of at least 3. This shape belongs to %s.", to_string(), _owners_to_string()));
	ERR_FAIL_COND_V_MSG(excess_vertex_count != 0, nullptr, vformat("Failed to build Jolt Physics concave polygon shape with %s. It must have a vertex count that is divisible by 3. This shape belongs to %s.", to_string(), _owners_to_string()));

	JPH::MeshShapeSettings shape_settings = make_mesh_settings(faces.ptr(), face_count, aabb);
	shape_settings.mActiveEdgeCosThresholdAngle = JoltProjectSettings::active_edge_threshold_cos;
	shape_settings.mPerTriangleUserData = JoltProjectSettings::enable_ray_cast_face_index;

	const JPH::ShapeSettings::ShapeResult shape_result = shape_settings.Create();
	ERR_FAIL_COND_V_MSG(shape_result.HasError(), nullptr, vformat("Failed to build Jolt Physics concave polygon shape with %s. It returned the following error: '%s'. This shape belongs to %s.", to_string(), to_godot(shape_result.GetError()), _owners_to_string()));

	return shape_result.Get();
}

AABB JoltConcavePolygonShape3D::_calculate_aabb() const {
	AABB result;

	for (int i = 0; i < faces.size(); ++i) {
		const Vector3 &vertex = faces[i];

		if (i == 0) {
			result.position = vertex;
		} else {
			result.expand_to(vertex);
		}
	}

	return result;
}

Variant JoltConcavePolygonShape3D::get_data() const {
	Dictionary data;
	data["faces"] = faces;
	data["backface_collision"] = back_face_collision;
	return data;
}

void JoltConcavePolygonShape3D::set_data(const Variant &p_data) {
	ERR_FAIL_COND(p_data.get_type() != Variant::DICTIONARY);

	const Dictionary data = p_data;

	const Variant maybe_faces = data.get("faces", Variant());
	ERR_FAIL_COND(maybe_faces.get_type() != Variant::PACKED_VECTOR3_ARRAY);

	const Variant maybe_back_face_collision = data.get("backface_collision", Variant());
	ERR_FAIL_COND(maybe_back_face_collision.get_type() != Variant::BOOL);

	faces = maybe_faces;
	back_face_collision = maybe_back_face_collision;

	aabb = _calculate_aabb();

	destroy();
}

String JoltConcavePolygonShape3D::to_string() const {
	return vformat("{vertex_count=%d}", faces.size());
}
