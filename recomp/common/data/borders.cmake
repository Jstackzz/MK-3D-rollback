# mk3d_border(<target> <game>): builds the game's border picture (borders/<game>.jpg beside this file) into its
# executable as the RCDATA resource BORDER. mk3d/border.cpp hands it to the renderer, which shows it behind the frame
# wherever the frame does not fill the window (the bars beside a 4:3 picture on a wide screen). The pictures are the
# owner's, 1920x1080, their middle behind the frame: only their edges show.
set(MK3D_BORDER_PICTURES ${CMAKE_CURRENT_LIST_DIR}/borders)

function(mk3d_border target game)
    set(picture ${MK3D_BORDER_PICTURES}/${game}.jpg)
    if(NOT EXISTS ${picture})
        message(FATAL_ERROR "no border picture: ${picture}")
    endif()
    set(rc ${CMAKE_CURRENT_BINARY_DIR}/${target}-border.rc)
    file(CONFIGURE OUTPUT ${rc} CONTENT "// the border picture, made by mk3d_border (recomp/common/data/borders.cmake)
BORDER RCDATA \"${picture}\"
" @ONLY)
    # the picture changed: the resources again (the resource compiler names no files it reads)
    set_source_files_properties(${rc} PROPERTIES OBJECT_DEPENDS "${picture}")
    target_sources(${target} PRIVATE ${rc})
endfunction()
