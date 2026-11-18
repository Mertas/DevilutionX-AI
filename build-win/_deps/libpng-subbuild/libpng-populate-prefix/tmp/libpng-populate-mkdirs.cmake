# Distributed under the OSI-approved BSD 3-Clause License.  See accompanying
# file Copyright.txt or https://cmake.org/licensing for details.

cmake_minimum_required(VERSION 3.5)

# If CMAKE_DISABLE_SOURCE_CHANGES is set to true and the source directory is an
# existing directory in our source tree, calling file(MAKE_DIRECTORY) on it
# would cause a fatal error, even though it would be a no-op.
if(NOT EXISTS "F:/My/DevilutionX-AI/build-win/_deps/libpng-src")
  file(MAKE_DIRECTORY "F:/My/DevilutionX-AI/build-win/_deps/libpng-src")
endif()
file(MAKE_DIRECTORY
  "F:/My/DevilutionX-AI/build-win/_deps/libpng-build"
  "F:/My/DevilutionX-AI/build-win/_deps/libpng-subbuild/libpng-populate-prefix"
  "F:/My/DevilutionX-AI/build-win/_deps/libpng-subbuild/libpng-populate-prefix/tmp"
  "F:/My/DevilutionX-AI/build-win/_deps/libpng-subbuild/libpng-populate-prefix/src/libpng-populate-stamp"
  "F:/My/DevilutionX-AI/build-win/_deps/libpng-subbuild/libpng-populate-prefix/src"
  "F:/My/DevilutionX-AI/build-win/_deps/libpng-subbuild/libpng-populate-prefix/src/libpng-populate-stamp"
)

set(configSubDirs )
foreach(subDir IN LISTS configSubDirs)
    file(MAKE_DIRECTORY "F:/My/DevilutionX-AI/build-win/_deps/libpng-subbuild/libpng-populate-prefix/src/libpng-populate-stamp/${subDir}")
endforeach()
if(cfgdir)
  file(MAKE_DIRECTORY "F:/My/DevilutionX-AI/build-win/_deps/libpng-subbuild/libpng-populate-prefix/src/libpng-populate-stamp${cfgdir}") # cfgdir has leading slash
endif()
