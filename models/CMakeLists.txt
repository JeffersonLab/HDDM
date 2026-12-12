set(MODELS exam1x sample_mc sample_s simple1 test1)
set(CLASSES x       mc          s       a      v  )

if(HDF5_FOUND)
    list(APPEND EXTRA_LIBRARIES ${HDF5_LIBRARIES} ${HDF5_HL_LIBRARIES})
    list(APPEND EXTRA_INCLUDE_DIRS ${HDF5_INCLUDE_DIRS})
    set(HDF5_SUPPORT 1)
endif()

if(XROOTD_FOUND)
    list(APPEND EXTRA_LIBRARIES ${XROOTD_LIBRARIES})
    list(APPEND EXTRA_INCLUDE_DIRS ${XROOTD_INCLUDE_DIRS})
    string(JOIN "," XROOTD_LIBRARIES_STRING ${XROOTD_LIBRARIES})
    string(JOIN "," XROOTD_INCLUDE_DIRS_STRING ${XROOTD_INCLUDE_DIRS})
    set(XROOTD_SUPPORT 1)
endif()

list(APPEND MODEL_INCLUDE_DIRS ${PROJECT_BINARY_DIR}
                               ${CMAKE_CURRENT_BINARY_DIR}
                               ${CMAKE_CURRENT_SOURCE_DIR}
                               ${CMAKE_SOURCE_DIR}/src
                               ${CMAKE_SOURCE_DIR}/xstream/include
                               ${XercesC_INCLUDE_DIRS}
                               ${BZIP2_INCLUDE_DIRS}
                               ${ZLIB_INCLDUE_DIRS}
    )

add_custom_target(python_modules)

set(CMAKE_MSVCIDE_RUN_PATH ${CMAKE_INSTALL_PREFIX}/bin)

list(JOIN HDF5_INCLUDE_DIRS "," HDF5_INCLUDE_PATH)
list(JOIN HDF5_LIBRARIES "," HDF5_LIBRARY_PATH)
list(JOIN HDF5_HL_LIBRARIES "," HDF5_HL_LIBRARY_PATH)
string(JOIN "," HDF5_LIBRARY_PATHS ${HDF5_HL_LIBRARY_PATH} ${HDF5_LIBRARY_PATH})
list(LENGTH MODELS count)
math(EXPR count "${count}-1")
foreach(i RANGE ${count})
   list(GET MODELS ${i} model)
   list(GET CLASSES ${i} class)
   # the generated files are made again when the model or the generator changes
   add_custom_command(OUTPUT hddm_${class}.c
     COMMAND hddm-c ${CMAKE_CURRENT_SOURCE_DIR}/${model}.hddm
     DEPENDS hddm-c ${CMAKE_CURRENT_SOURCE_DIR}/${model}.hddm
   )
   add_custom_command(OUTPUT hddm_${class}++.cpp
     COMMAND hddm-cpp ${CMAKE_CURRENT_SOURCE_DIR}/${model}.hddm
     DEPENDS hddm-cpp ${CMAKE_CURRENT_SOURCE_DIR}/${model}.hddm
   )
   if(ENABLE_ISTREAM_OVER_XROOTD AND ENABLE_ISTREAM_OVER_HTTP)
       if(XROOTD_FOUND)
           add_custom_target(python_module_${class}
             COMMAND hddm-py ${CMAKE_CURRENT_SOURCE_DIR}/${model}.hddm
             COMMAND ${CMAKE_SOURCE_DIR}/scripts/python_module_builder.sh
                     HDDM_DIR=${CMAKE_INSTALL_PREFIX}
                     XSTREAM_SRC=${CMAKE_SOURCE_DIR}/xstream
                     XSTREAM_DIR=${CMAKE_BINARY_DIR}/xstream
                     HDDM_SRC=${CMAKE_SOURCE_DIR}/src
                     HDF5_INCLUDE_DIRS=${HDF5_INCLUDE_PATH}
                     HDF5_LIBRARIES=${HDF5_LIBRARY_PATHS}
                     HTTP_ISTREAM=${CMAKE_BINARY_DIR}/httpstream
                     HTTP_ISTREAM_LIBS="cpr_static,curl_static,ssl,crypto,z"
                     XROOTD_ISTREAM=${CMAKE_BINARY_DIR}/xrootdstream
                     XROOTD_INCLUDE_DIRS=${XROOTD_INCLUDE_DIRS_STRING}
                     XROOTD_LIBRARIES=${XROOTD_LIBRARIES_STRING}
                     #XROOTD_ISTREAM_LIBS="XrdCl_static,XrdCrypto_static,XrdUtils_static,XrdXml_static"
                     XROOTD_ISTREAM_LIBS="XrdCl,XrdCrypto,XrdUtils,XrdXml"
                     COMPILER_STD_OPTION="-std=c++20"
                     ${CMAKE_CURRENT_BINARY_DIR}/setup_hddm_${class}.py
             DEPENDS hddm_${class}++.cpp xstream
             DEPENDS hddm_${class}++.cpp httpstream
             DEPENDS hddm_${class}++.cpp xrootdstream
           )
       elseif(NOT WIN32)
           add_custom_target(python_module_${class}
             COMMAND hddm-py ${CMAKE_CURRENT_SOURCE_DIR}/${model}.hddm
             COMMAND ${CMAKE_SOURCE_DIR}/scripts/python_module_builder.sh
                     HDDM_DIR=${CMAKE_INSTALL_PREFIX}
                     XSTREAM_SRC=${CMAKE_SOURCE_DIR}/xstream
                     XSTREAM_DIR=${CMAKE_BINARY_DIR}/xstream
                     HDDM_SRC=${CMAKE_SOURCE_DIR}/src
                     HDF5_INCLUDE_DIRS=${HDF5_INCLUDE_PATH}
                     HDF5_LIBRARIES=${HDF5_LIBRARY_PATHS}
                     HTTP_ISTREAM=${CMAKE_BINARY_DIR}/httpstream
                     HTTP_ISTREAM_LIBS="cpr_static,curl_static,ssl,crypto,z"
                     XROOTD_ISTREAM=${CMAKE_BINARY_DIR}/xrootdstream
                     #XROOTD_ISTREAM_LIBS="XrdCl_static,XrdCrypto_static,XrdUtils_static,XrdXml_static"
                     XROOTD_ISTREAM_LIBS="XrdCl,XrdCrypto,XrdUtils,XrdXml"
                     COMPILER_STD_OPTION="-std=c++20"
                     ${CMAKE_CURRENT_BINARY_DIR}/setup_hddm_${class}.py
             DEPENDS hddm_${class}++.cpp xstream
             DEPENDS hddm_${class}++.cpp httpstream
             DEPENDS hddm_${class}++.cpp xrootdstream
           )
       else()
           add_custom_target(python_module_${class}
             COMMAND hddm-py ${CMAKE_CURRENT_SOURCE_DIR}/${model}.hddm
             COMMAND ${CMAKE_SOURCE_DIR}/scripts/python_module_builder.sh
                     HDDM_DIR=${CMAKE_INSTALL_PREFIX}
                     XSTREAM_SRC=${CMAKE_SOURCE_DIR}/xstream
                     XSTREAM_DIR=${CMAKE_BINARY_DIR}/xstream
                     HDDM_SRC=${CMAKE_SOURCE_DIR}/src
                     HDF5_INCLUDE_DIRS=${HDF5_INCLUDE_PATH}
                     HDF5_LIBRARIES="libhdf5_hl,libhdf5"
                     HTTP_ISTREAM=${CMAKE_BINARY_DIR}/httpstream
                     HTTP_ISTREAM_LIBS="cpr,libcurl,libssl,libcrypto,zlib,Advapi32,Crypt32"
                     COMPILER_STD_OPTION="-std=c++20"
                     ${CMAKE_CURRENT_BINARY_DIR}/setup_hddm_${class}.py
             DEPENDS hddm_${class}++.cpp xstream
             DEPENDS hddm_${class}++.cpp httpstream
           )
       endif()
   elseif(ENABLE_ISTREAM_OVER_XROOTD)
       if(XROOTD_FOUND)
           add_custom_target(python_module_${class}
             COMMAND hddm-py ${CMAKE_CURRENT_SOURCE_DIR}/${model}.hddm
             COMMAND ${CMAKE_SOURCE_DIR}/scripts/python_module_builder.sh
                     HDDM_DIR=${CMAKE_INSTALL_PREFIX}
                     XSTREAM_SRC=${CMAKE_SOURCE_DIR}/xstream
                     XSTREAM_DIR=${CMAKE_BINARY_DIR}/xstream
                     HDDM_SRC=${CMAKE_SOURCE_DIR}/src
                     HDF5_INCLUDE_DIRS=${HDF5_INCLUDE_PATH}
                     HDF5_LIBRARIES=${HDF5_LIBRARY_PATHS}
                     XROOTD_ISTREAM=${CMAKE_BINARY_DIR}/xrootdstream
                     XROOTD_INCLUDE_DIRS=${XROOTD_INCLUDE_DIRS_STRING}
                     XROOTD_LIBRARIES=${XROOTD_LIBRARIES_STRING}
                     #XROOTD_ISTREAM_LIBS="XrdCl_static,XrdCrypto_static,XrdUtils_static,XrdXml_static"
                     XROOTD_ISTREAM_LIBS="XrdCl,XrdCrypto,XrdUtils,XrdXml"
                     COMPILER_STD_OPTION="-std=c++20"
                     ${CMAKE_CURRENT_BINARY_DIR}/setup_hddm_${class}.py
             DEPENDS hddm_${class}++.cpp xstream
             DEPENDS hddm_${class}++.cpp xrootdstream
           )
       elseif(NOT WIN32)
           add_custom_target(python_module_${class}
             COMMAND hddm-py ${CMAKE_CURRENT_SOURCE_DIR}/${model}.hddm
             COMMAND ${CMAKE_SOURCE_DIR}/scripts/python_module_builder.sh
                     HDDM_DIR=${CMAKE_INSTALL_PREFIX}
                     XSTREAM_SRC=${CMAKE_SOURCE_DIR}/xstream
                     XSTREAM_DIR=${CMAKE_BINARY_DIR}/xstream
                     HDDM_SRC=${CMAKE_SOURCE_DIR}/src
                     HDF5_INCLUDE_DIRS=${HDF5_INCLUDE_PATH}
                     HDF5_LIBRARIES=${HDF5_LIBRARY_PATHS}
                     XROOTD_ISTREAM=${CMAKE_BINARY_DIR}/xrootdstream
                     #XROOTD_ISTREAM_LIBS="XrdCl_static,XrdCrypto_static,XrdUtils_static,XrdXml_static"
                     XROOTD_ISTREAM_LIBS="XrdCl,XrdCrypto,XrdUtils,XrdXml"
                     COMPILER_STD_OPTION="-std=c++20"
                     ${CMAKE_CURRENT_BINARY_DIR}/setup_hddm_${class}.py
             DEPENDS hddm_${class}++.cpp xstream
             DEPENDS hddm_${class}++.cpp xrootdstream
           )
       else()
           add_custom_target(python_module_${class}
             COMMAND hddm-py ${CMAKE_CURRENT_SOURCE_DIR}/${model}.hddm
             COMMAND ${CMAKE_SOURCE_DIR}/scripts/python_module_builder.sh
                     HDDM_DIR=${CMAKE_INSTALL_PREFIX}
                     XSTREAM_SRC=${CMAKE_SOURCE_DIR}/xstream
                     XSTREAM_DIR=${CMAKE_BINARY_DIR}/xstream
                     HDDM_SRC=${CMAKE_SOURCE_DIR}/src
                     HDF5_INCLUDE_DIRS=${HDF5_INCLUDE_PATH}
                     HDF5_LIBRARIES="libhdf5_hl,libhdf5"
                     COMPILER_STD_OPTION="-std=c++20"
                     ${CMAKE_CURRENT_BINARY_DIR}/setup_hddm_${class}.py
             DEPENDS hddm_${class}++.cpp xstream
           )
       endif()
   elseif(ENABLE_ISTREAM_OVER_HTTP)
       if(NOT WIN32)
           add_custom_target(python_module_${class}
             COMMAND hddm-py ${CMAKE_CURRENT_SOURCE_DIR}/${model}.hddm
             COMMAND ${CMAKE_SOURCE_DIR}/scripts/python_module_builder.sh
                     HDDM_DIR=${CMAKE_INSTALL_PREFIX}
                     XSTREAM_SRC=${CMAKE_SOURCE_DIR}/xstream
                     XSTREAM_DIR=${CMAKE_BINARY_DIR}/xstream
                     HDDM_SRC=${CMAKE_SOURCE_DIR}/src
                     HDF5_INCLUDE_DIRS=${HDF5_INCLUDE_PATH}
                     HDF5_LIBRARIES=${HDF5_LIBRARY_PATHS}
                     HTTP_ISTREAM=${CMAKE_BINARY_DIR}/httpstream
                     HTTP_ISTREAM_LIBS="cpr_static,curl_static,ssl,crypto,z"
                     COMPILER_STD_OPTION="-std=c++20"
                     ${CMAKE_CURRENT_BINARY_DIR}/setup_hddm_${class}.py
             DEPENDS hddm_${class}++.cpp xstream
             DEPENDS hddm_${class}++.cpp httpstream
           )
       else()
           add_custom_target(python_module_${class}
             COMMAND hddm-py ${CMAKE_CURRENT_SOURCE_DIR}/${model}.hddm
             COMMAND ${CMAKE_SOURCE_DIR}/scripts/python_module_builder.sh
                     HDDM_DIR=${CMAKE_INSTALL_PREFIX}
                     XSTREAM_SRC=${CMAKE_SOURCE_DIR}/xstream
                     XSTREAM_DIR=${CMAKE_BINARY_DIR}/xstream
                     HDDM_SRC=${CMAKE_SOURCE_DIR}/src
                     HDF5_INCLUDE_DIRS=${HDF5_INCLUDE_PATH}
                     HDF5_LIBRARIES="libhdf5_hl,libhdf5"
                     HTTP_ISTREAM=${CMAKE_BINARY_DIR}/httpstream
                     HTTP_ISTREAM_LIBS="cpr,libcurl,libssl,libcrypto,zlib,Advapi32,Crypt32"
                     COMPILER_STD_OPTION="-std=c++20"
                     ${CMAKE_CURRENT_BINARY_DIR}/setup_hddm_${class}.py
             DEPENDS hddm_${class}++.cpp xstream
             DEPENDS hddm_${class}++.cpp httpstream
           )
       endif()
   else()
       if(NOT WIN32)
           add_custom_target(python_module_${class}
             COMMAND hddm-py ${CMAKE_CURRENT_SOURCE_DIR}/${model}.hddm
             COMMAND ${CMAKE_SOURCE_DIR}/scripts/python_module_builder.sh
                     HDDM_DIR=${CMAKE_INSTALL_PREFIX}
                     XSTREAM_SRC=${CMAKE_SOURCE_DIR}/xstream
                     XSTREAM_DIR=${CMAKE_BINARY_DIR}/xstream
                     HDDM_SRC=${CMAKE_SOURCE_DIR}/src
                     HDF5_INCLUDE_DIRS=${HDF5_INCLUDE_PATH}
                     HDF5_LIBRARIES=${HDF5_LIBRARY_PATHS}
                     COMPILER_STD_OPTION="-std=c++20"
                     ${CMAKE_CURRENT_BINARY_DIR}/setup_hddm_${class}.py
             DEPENDS hddm_${class}++.cpp xstream
           )
       else()
           add_custom_target(python_module_${class}
             COMMAND hddm-py ${CMAKE_CURRENT_SOURCE_DIR}/${model}.hddm
             COMMAND ${CMAKE_SOURCE_DIR}/scripts/python_module_builder.sh
                     HDDM_DIR=${CMAKE_INSTALL_PREFIX}
                     XSTREAM_SRC=${CMAKE_SOURCE_DIR}/xstream
                     XSTREAM_DIR=${CMAKE_BINARY_DIR}/xstream
                     HDDM_SRC=${CMAKE_SOURCE_DIR}/src
                     HDF5_INCLUDE_DIRS=${HDF5_INCLUDE_PATH}
                     HDF5_LIBRARIES="libhdf5_hl,libhdf5"
                     COMPILER_STD_OPTION="-std=c++20"
                     ${CMAKE_CURRENT_BINARY_DIR}/setup_hddm_${class}.py
             DEPENDS hddm_${class}++.cpp xstream
           )
       endif()
   endif()
   add_dependencies(python_modules python_module_${class})
   add_library(${model} STATIC hddm_${class}.c hddm_${class}++.cpp)
   target_include_directories(${model} PUBLIC ${MODEL_INCLUDE_DIRS})
   install(TARGETS ${model} DESTINATION lib)
endforeach()
