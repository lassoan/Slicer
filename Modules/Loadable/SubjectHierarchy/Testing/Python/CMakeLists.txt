#-----------------------------------------------------------------------------
set(EXTENSION_TEST_PYTHON_SCRIPTS
  SubjectHierarchyDragAndDropTest.py
  SubjectHierarchyFolderOpacityTest.py
  SubjectHierarchyFoldersTest1.py
  SubjectHierarchyMouseDragAndDropTest.py
  SubjectHierarchyRepeatedItemsTest.py
  )

set(EXTENSION_TEST_PYTHON_RESOURCES
  )

if(Slicer_USE_QtTesting AND Slicer_USE_PYTHONQT)
  slicerMacroBuildScriptedModule(
    NAME SubjectHierarchyCorePluginsSelfTest
    SCRIPTS SubjectHierarchyCorePluginsSelfTest.py
    )
  slicer_add_python_unittest(SCRIPT SubjectHierarchyCorePluginsSelfTest.py)

  slicerMacroBuildScriptedModule(
    NAME SubjectHierarchyGenericSelfTest
    SCRIPTS SubjectHierarchyGenericSelfTest.py
    )
  slicer_add_python_unittest(SCRIPT SubjectHierarchyGenericSelfTest.py RESOURCE_LOCK DICOMDatabase)
endif()

#-----------------------------------------------------------------------------
if(CMAKE_CONFIGURATION_TYPES)
  set(MODULE_BUILD_DIR "")
  foreach(config ${CMAKE_CONFIGURATION_TYPES})
    list(APPEND MODULE_BUILD_DIR "${CMAKE_BINARY_DIR}/${Slicer_QTLOADABLEMODULES_LIB_DIR}/${config}")
  endforeach()
else()
  set(MODULE_BUILD_DIR "${CMAKE_BINARY_DIR}/${Slicer_QTLOADABLEMODULES_LIB_DIR}")
endif()

foreach(scriptName ${EXTENSION_TEST_PYTHON_SCRIPTS})
  slicer_add_python_unittest(
    SCRIPT ${scriptName}
    SLICER_ARGS --disable-cli-modules
                --no-main-window
                --additional-module-paths
                  ${MODULE_BUILD_DIR}
                  ${CMAKE_BINARY_DIR}/${Slicer_QTSCRIPTEDMODULES_LIB_DIR}
    TESTNAME_PREFIX nomainwindow_
    )
endforeach()

# Drag-and-drop can only be simulated with mouse events if Qt's own drag loop is used,
# and not the drag loop of the operating system.
set_tests_properties(py_nomainwindow_SubjectHierarchyMouseDragAndDropTest PROPERTIES
  ENVIRONMENT "QT_QPA_PLATFORM=minimal"
  )
