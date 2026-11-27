from conan import ConanFile
from conan.tools.build import check_min_cppstd
from conan.tools.cmake import CMake, CMakeDeps, CMakeToolchain, cmake_layout
from conan.tools.files import get


class CppPgConan(ConanFile):
    name = "cpp-pg"
    version = "0.1.0"
    package_type = "library"
    description = "PostgreSQL transactions and coroutine tasks for C++23"
    url = "https://github.com/streetms/cpp-pg"

    settings = "os", "compiler", "build_type", "arch"
    options = {"shared": [True, False], "fPIC": [True, False]}
    default_options = {
        "shared": False,
        "fPIC": True,
        "boost/*:header_only": True,
    }

    def config_options(self):
        if self.settings.os == "Windows":
            self.options.rm_safe("fPIC")

    def configure(self):
        if self.options.shared:
            self.options.rm_safe("fPIC")

    def requirements(self):
        self.requires(
            "boost/1.90.0",
            headers=True,
            libs=False,
            transitive_headers=False,
            transitive_libs=False,
        )
        self.requires("libpqxx/8.0.1", transitive_headers=False)

    def validate(self):
        check_min_cppstd(self, "23")

    def layout(self):
        cmake_layout(self)

    def source(self):
        get(self, **self.conan_data["sources"][self.version])

    def generate(self):
        CMakeDeps(self).generate()
        toolchain = CMakeToolchain(self)
        toolchain.user_presets_path = False
        toolchain.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()

    def package(self):
        CMake(self).install()

    def package_info(self):
        self.cpp_info.libs = ["cpppg"]
        self.cpp_info.set_property("cmake_file_name", "cpppg")
        self.cpp_info.set_property("cmake_target_name", "cpppg::cpppg")
        if self.settings.os in ("Linux", "FreeBSD"):
            self.cpp_info.system_libs = ["pthread"]
