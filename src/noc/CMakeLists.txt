########################################
###      DRAMSys::noc                ###
########################################

option(DRAMSYS_ENABLE_SKC_NOC "Enable the SkyeChip/RAPTuner NoC backend" OFF)

add_library(noc SHARED
    NoC.cpp
)

target_include_directories(noc PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

target_compile_features(noc PUBLIC cxx_std_17)

if(DRAMSYS_ENABLE_SKC_NOC)
    target_sources(noc PRIVATE skc/SkcNoC.cpp)
    target_compile_definitions(noc PUBLIC SKC_NOC)
endif()

target_link_libraries(noc
    PUBLIC
        SystemC::systemc
    PRIVATE
        ${CMAKE_DL_LIBS}
)

add_library(DRAMSys::noc ALIAS noc)
