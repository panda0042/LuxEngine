target_sources(LuxEditorUi PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/Private/LuxEditor/Scene/SelectionTransform.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Private/LuxEditor/Scene/SceneHistory.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Private/LuxEditor/Scene/SceneTabSession.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Private/LuxEditor/Scene/EditorSnapshot.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Private/LuxEditor/Scene/EditorDocument.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Private/LuxEditor/Scene/SceneAuthoringIO.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Private/LuxEditor/Scene/SceneHierarchy.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Private/LuxEditor/Scene/PostProcessControls.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Private/LuxEditor/Scene/SceneSettingsDialog.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Private/LuxEditor/Scene/SceneDependencies.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Private/LuxEditor/Scene/ModelImport.cpp"
)
