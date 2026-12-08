# Additional clean files
cmake_minimum_required(VERSION 3.16)

if("${CONFIG}" STREQUAL "" OR "${CONFIG}" STREQUAL "Release")
  file(REMOVE_RECURSE
  "CMakeFiles\\review_checks_autogen.dir\\AutogenUsed.txt"
  "CMakeFiles\\review_checks_autogen.dir\\ParseCache.txt"
  "review_checks_autogen"
  )
endif()
