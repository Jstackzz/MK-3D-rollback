# mk3d_rank_badges(<target> [BIG]): builds the rank badges (the pictures in ranks/ beside this file, from
# tools/py/make_ranks.py) into a game's executable as RCDATA resources, RANK_<name> (the file's name without .png, in
# capitals, '_' for '-': mk-god-big.png is RANK_MK_GOD_BIG). mk3d/ranks.cpp draws them from there: no badge lies beside
# the games any more (the package's ranks folder until 2.0.5), so nobody can swap one for another. BIG: the larger
# pictures (*-big.png) too, which only Deadly Alliance draws (ranks.cpp kSpecial).
set(MK3D_RANKS_PICTURES ${CMAKE_CURRENT_LIST_DIR}/ranks)

function(mk3d_rank_badges target)
    cmake_parse_arguments(ARG "BIG" "" "" ${ARGN})
    file(GLOB pictures CONFIGURE_DEPENDS ${MK3D_RANKS_PICTURES}/*.png)
    set(text "// the rank badges, made by mk3d_rank_badges (recomp/common/data/ranks.cmake)
")
    set(built)
    foreach(png ${pictures})
        get_filename_component(stem ${png} NAME_WE)
        if(stem MATCHES "-big$" AND NOT ARG_BIG)
            continue()
        endif()
        if(NOT stem MATCHES "^[a-z0-9-]+$")
            message(FATAL_ERROR "a rank badge's name has more than small letters, digits and dashes: ${png}")
        endif()
        string(TOUPPER ${stem} name)
        string(REPLACE "-" "_" name ${name})
        string(APPEND text "RANK_${name} RCDATA \"${png}\"
")
        list(APPEND built ${png})
    endforeach()
    if(NOT built)
        message(FATAL_ERROR "no rank badges in ${MK3D_RANKS_PICTURES}")
    endif()
    set(rc ${CMAKE_CURRENT_BINARY_DIR}/${target}-ranks.rc)
    file(CONFIGURE OUTPUT ${rc} CONTENT "${text}" @ONLY)
    # a badge changed: the resources again (the resource compiler names no files it reads)
    set_source_files_properties(${rc} PROPERTIES OBJECT_DEPENDS "${built}")
    target_sources(${target} PRIVATE ${rc})
endfunction()
