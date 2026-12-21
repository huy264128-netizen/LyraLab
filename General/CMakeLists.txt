add_library(General STATIC)
lyralab_add_sources(General)
target_include_directories(General PUBLIC include)
target_link_libraries(General PUBLIC Qt6::Core MaoTL::MaoTL)

set(LYRALAB_RPC_BLOCK_SIZE "16384" CACHE STRING
    "MaoTL RPC transport block size in bytes")
if(NOT LYRALAB_RPC_BLOCK_SIZE MATCHES "^[1-9][0-9]*$")
    message(FATAL_ERROR "LYRALAB_RPC_BLOCK_SIZE must be a positive integer")
endif()
target_compile_definitions(General PUBLIC LYRALAB_RPC_BLOCK_SIZE=${LYRALAB_RPC_BLOCK_SIZE})
