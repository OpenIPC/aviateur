file(GLOB GUI_SRC_LIST
        *.cpp
        *.c
        *.h
)

if (APPLE)
    list(APPEND GUI_SRC_LIST update_checker_mac.mm)
endif ()

target_sources(${PROJECT_NAME} PRIVATE ${GUI_SRC_LIST})
