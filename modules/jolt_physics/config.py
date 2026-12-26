def can_build(env, platform):
    return not env["disable_physics_3d"]


def get_opts(platform):
    from SCons.Variables import BoolVariable

    return [
        BoolVariable("jolt_index_concave_grids", "Try checked grid indexing for large concave meshes in single-precision templates", False),
    ]


def configure(env):
    pass
