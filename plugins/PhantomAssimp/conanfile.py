from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain

# Formats this plugin imports. Everything else stays out of the build: glTF,
# FBX and OBJ are the engine's own, PLY is the point cloud resource's, DXF is
# PhantomDime's, and assimp's "STEP" importer only reads IFC. Collada is here
# for robots: URDF meshes are STL or DAE more often than anything else.
#
# assimp comes from conan/recipes: conancenter's recipe as is, except that it
# can build with glTF off (see the "Phantom Studio" note in it).
ENABLED_IMPORTERS = {"with_stl", "with_collada"}

ASSIMP_FORMAT_OPTIONS = [
    "with_3d", "with_3ds", "with_3ds_exporter", "with_3mf",
    "with_3mf_exporter", "with_ac", "with_amf", "with_ase", "with_assbin",
    "with_assbin_exporter", "with_assxml_exporter", "with_assjson_exporter",
    "with_b3d", "with_blend", "with_bvh", "with_ms3d", "with_cob",
    "with_collada", "with_collada_exporter", "with_csm", "with_dxf",
    "with_fbx", "with_fbx_exporter", "with_gltf", "with_gltf_exporter",
    "with_hmp", "with_ifc", "with_irr", "with_irrmesh", "with_lwo", "with_lws",
    "with_md2", "with_md3", "with_md5", "with_mdc", "with_mdl", "with_mmd",
    "with_ndo", "with_nff", "with_obj", "with_obj_exporter", "with_off",
    "with_ogre", "with_opengex", "with_opengex_exporter", "with_pbrt_exporter",
    "with_ply", "with_ply_exporter", "with_q3bsp", "with_q3d", "with_raw",
    "with_sib", "with_smd", "with_step", "with_step_exporter", "with_stl",
    "with_stl_exporter", "with_terragen", "with_x", "with_x_exporter",
    "with_x3d", "with_x3d_exporter", "with_xgl", "with_m3d",
    "with_m3d_exporter", "with_iqm",
]


class PhantomAssimpConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    default_options = {
        "assimp/*:shared": False,
        "assimp/*:fPIC": True,
        **{f"assimp/*:{name}": name in ENABLED_IMPORTERS
           for name in ASSIMP_FORMAT_OPTIONS},
    }

    def requirements(self):
        self.requires("assimp/6.0.6")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
