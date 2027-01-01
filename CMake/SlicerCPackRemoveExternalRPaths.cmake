#
# Install script that removes absolute run-path entries from the ELF files of
# a Linux package.
#
# Files that are copied into the package from a build tree (for example with
# install(FILES|PROGRAMS|DIRECTORY)) keep the RPATH/RUNPATH written by the
# linker, which is an absolute path on the build machine. Such entries cannot
# resolve anything in a relocatable package, and they disclose the build
# directory. Entries that are relative to the file ($ORIGIN) are kept.
#
# This is the Linux counterpart of the run-path cleanup done for the macOS
# bundle by Utilities/Scripts/SlicerBundleCloseDeps.py.
#

set(_root "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}")

# Only process the staging directory of a package. A plain "install" may target
# a prefix shared with other software, whose files must not be modified.
if(NOT _root MATCHES "_CPack_Packages")
  return()
endif()

file(GLOB_RECURSE _files LIST_DIRECTORIES FALSE "${_root}/*")

set(_modified_count 0)
foreach(_file IN LISTS _files)
  if(IS_SYMLINK "${_file}")
    continue()
  endif()
  file(READ "${_file}" _magic LIMIT 4 HEX)
  if(NOT _magic STREQUAL "7f454c46")
    continue()
  endif()

  unset(_rpath)
  unset(_runpath)
  file(READ_ELF "${_file}" RPATH _rpath RUNPATH _runpath CAPTURE_ERROR _error)
  # RUNPATH takes precedence over RPATH if both are set
  set(_entries "${_runpath}")
  if(NOT _entries)
    set(_entries "${_rpath}")
  endif()
  if(NOT _entries)
    continue()
  endif()

  set(_kept_entries)
  set(_removed_entries)
  foreach(_entry IN LISTS _entries)
    if(IS_ABSOLUTE "${_entry}")
      list(APPEND _removed_entries "${_entry}")
    else()
      list(APPEND _kept_entries "${_entry}")
    endif()
  endforeach()
  if(NOT _removed_entries)
    continue()
  endif()

  file(RELATIVE_PATH _relative_file "${_root}" "${_file}")
  message(STATUS "Removing external run-path from ${_relative_file}: ${_removed_entries}")
  if(_kept_entries)
    string(REPLACE ";" ":" _new_rpath "${_kept_entries}")
    file(RPATH_SET FILE "${_file}" NEW_RPATH "${_new_rpath}")
  else()
    file(RPATH_REMOVE FILE "${_file}")
  endif()
  math(EXPR _modified_count "${_modified_count} + 1")
endforeach()

message(STATUS "Removed external run-paths from ${_modified_count} files")
