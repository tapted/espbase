add_library(espbase_emulated STATIC
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/espbase/mac_address.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/espbase/shutdown_registry.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/espbase/nvs_store.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/espbase/pm_lock.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/esp-idf/freertos.cpp"
)

# Emulated headers take precedence over hardware headers in ../src
target_include_directories(espbase_emulated PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/esp-idf/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
