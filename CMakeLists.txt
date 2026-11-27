cmake_minimum_required(VERSION 3.25)
project(cpppg VERSION 0.1.0 LANGUAGES CXX)

include(GNUInstallDirs)

find_package(Boost REQUIRED)
find_package(libpqxx REQUIRED)
find_package(Threads REQUIRED)

add_library(cpppg
    src/Database.cpp
    src/ConnectionPool.cpp
    src/Connection.cpp
    src/Result.cpp
    src/Transaction.cpp
)
add_library(cpppg::cpppg ALIAS cpppg)

target_compile_features(cpppg PUBLIC cxx_std_23)
target_include_directories(cpppg
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
set_target_properties(cpppg PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)

if(TARGET Boost::headers)
    target_link_libraries(cpppg PRIVATE Boost::headers)
elseif(TARGET Boost::boost)
    target_link_libraries(cpppg PRIVATE Boost::boost)
endif()

target_link_libraries(cpppg PRIVATE libpqxx::pqxx Threads::Threads)

install(TARGETS cpppg
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
