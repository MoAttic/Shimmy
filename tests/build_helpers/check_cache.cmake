# SPDX-License-Identifier: MIT
# The ThinLTO link of the fixture left its code in the cache.
file(GLOB kept "${LTO_CACHE}/llvmcache-*")
if(NOT kept)
    message(FATAL_ERROR "test_shimmy_build_helpers: ThinLTO left nothing in ${LTO_CACHE}")
endif()
