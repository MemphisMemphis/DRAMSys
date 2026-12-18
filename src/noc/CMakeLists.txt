########################################
###      DRAMSys::noc                ###
########################################

add_library(noc SHARED
    NoC.cpp
)

target_include_directories(noc PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

target_compile_features(noc PUBLIC cxx_std_17)

target_link_libraries(noc
    PUBLIC
        SystemC::systemc
)

add_library(DRAMSys::noc ALIAS noc)
