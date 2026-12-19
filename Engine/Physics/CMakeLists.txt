lux_engine_module(Physics
    PUBLIC_DEPENDENCIES LuxModuleCore
    PRIVATE_DEPENDENCIES Jolt::Jolt
    HEADERS
        Public/LuxEngine/Physics/GranularSand.hpp
        Public/LuxEngine/Physics/PhysicsEngine.hpp
        Public/LuxEngine/Physics/PhysicsWorld.hpp
    SOURCES
        Private/GranularSand.cpp
        Private/PhysicsEngine.cpp
        Private/PhysicsWorld.cpp
)
