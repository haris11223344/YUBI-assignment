from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain, cmake_layout


class BondPricingEngineConan(ConanFile):
    name = "yubi_bond_pricing"
    version = "0.1.0"
    settings = "os", "compiler", "build_type", "arch"

    default_options = {
        "boost/*:header_only": True,
        "drogon/*:with_orm": False,
        "drogon/*:with_ctl": False,
        "drogon/*:with_boost": False,
    }

    def requirements(self):
        self.requires("boost/1.86.0")
        self.requires("drogon/1.9.11")
        self.requires("libpqxx/7.10.5")
        self.requires("hiredis/1.3.0")
        self.requires("nlohmann_json/3.11.3")

    def build_requirements(self):
        self.test_requires("gtest/1.15.0")
        self.test_requires("benchmark/1.9.1")

    def layout(self):
        cmake_layout(self)

    def generate(self):
        deps = CMakeDeps(self)
        deps.generate()
        tc = CMakeToolchain(self)
        tc.variables["CMAKE_CXX_STANDARD"] = "20"
        tc.generate()

