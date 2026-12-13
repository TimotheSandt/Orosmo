# Construit xatlas (jpcy/xatlas) pour l'overlay port d'Orosmo : une bibliothèque statique et son en-tête.
cmake_minimum_required(VERSION 3.14)
project(xatlas LANGUAGES CXX)

add_library(xatlas STATIC source/xatlas/xatlas.cpp)
target_compile_features(xatlas PRIVATE cxx_std_11)
# Déterminisme : un seul thread (sinon l'ordre des tâches peut varier) et pas de fusion a*b+c en FMA (Clang la fait par défaut
# sur arm64), comme -ffp-contract=off du moteur (mk/engine.mk).
target_compile_definitions(xatlas PRIVATE XA_MULTITHREADED=0)
if(MSVC)
    target_compile_options(xatlas PRIVATE /fp:precise)
else()
    target_compile_options(xatlas PRIVATE -ffp-contract=off)
endif()
target_include_directories(xatlas INTERFACE $<INSTALL_INTERFACE:include>)

install(TARGETS xatlas EXPORT unofficial-xatlas-targets
    ARCHIVE DESTINATION lib
    LIBRARY DESTINATION lib
    RUNTIME DESTINATION bin)
install(FILES source/xatlas/xatlas.h DESTINATION include)
install(EXPORT unofficial-xatlas-targets
    NAMESPACE unofficial::xatlas::
    FILE unofficial-xatlas-config.cmake
    DESTINATION share/unofficial-xatlas)
