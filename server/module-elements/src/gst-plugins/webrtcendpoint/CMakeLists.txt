include(GNUInstallDirs) # CMAKE_INSTALL_*

set(CUSTOM_PREFIX "kurento")
set(INCLUDE_PREFIX "${CMAKE_INSTALL_INCLUDEDIR}/${CUSTOM_PREFIX}/webrtcendpoint")

set(KMS_ICE_SOURCES
  kmsicecandidate.c
  kmsicebaseagent.c
  kmsiceniceagent.c
)

set(KMS_ICE_HEADERS
  kmsicecandidate.h
  kmsicebaseagent.h
  kmsiceniceagent.h
)

set(KMS_WEBRTC_DATA_PROTOCOL_SOURCES
  kmswebrtcdatasessionbin.c
  kmswebrtcdatachannelbin.c
  kmswebrtcdatachannel.c
)

set(KMS_WEBRTC_DATA_PROTOCOL_HEADERS
  kmswebrtcdatasessionbin.h
  kmswebrtcdatachannelbin.h
  kmswebrtcdatachannel.h
  kmswebrtcdatachannelstate.h
  kmswebrtcdatachannelpriority.h
  kmswebrtcdataproto.h
  kmswebrtcdatachannelutil.h
)

set(KMS_WEBRTC_DATA_PROTOCOL_ENUM_HEADERS
  kmswebrtcdatachannelstate.h
  kmswebrtcdatachannelpriority.h
)

add_glib_enumtypes (
  KMS_WEBRTC_DATA_PROTOCOL_SOURCES
  KMS_WEBRTC_DATA_PROTOCOL_HEADERS
  kms-webrtc-enumtypes
  KMS
  ${KMS_WEBRTC_DATA_PROTOCOL_ENUM_HEADERS}
)

add_glib_marshal (
  KMS_WEBRTC_DATA_PROTOCOL_SOURCES
  KMS_WEBRTC_DATA_PROTOCOL_HEADERS
  kms-webrtc-data-marshal
  __kms_webrtc_data_marshal
)

add_library(webrtcdataproto SHARED
  ${KMS_WEBRTC_DATA_PROTOCOL_SOURCES}
  ${KMS_WEBRTC_DATA_PROTOCOL_HEADERS}
)
if(SANITIZERS_ENABLED)
  add_sanitizers(webrtcdataproto)
endif()

target_link_libraries(webrtcdataproto
  ${KmsGstCommons_LIBRARIES}
  ${gstreamer-1.0_LIBRARIES}
  ${gstreamer-base-1.0_LIBRARIES}
  ${gstreamer-app-1.0_LIBRARIES}
  ${gstreamer-sctp-1.0_LIBRARIES}
)

set_property (TARGET webrtcdataproto
  PROPERTY INCLUDE_DIRECTORIES
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_BINARY_DIR}
    ${CMAKE_CURRENT_BINARY_DIR}/../../..
    ${KmsGstCommons_INCLUDE_DIRS}
    ${gstreamer-1.0_INCLUDE_DIRS}
    ${gstreamer-sctp-1.0_INCLUDE_DIRS}
)

set_target_properties(webrtcdataproto PROPERTIES PUBLIC_HEADER "${KMS_WEBRTC_DATA_PROTOCOL_HEADERS}")
set_target_properties(webrtcdataproto PROPERTIES VERSION ${PROJECT_VERSION} SOVERSION ${PROJECT_VERSION_MAJOR})

install(
  TARGETS webrtcdataproto
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
  LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
  ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
  PUBLIC_HEADER DESTINATION ${INCLUDE_PREFIX}
)

set(KMS_WEBRTC_SOURCES
  kmswebrtcbaseconnection.c
  kmswebrtcconnection.c
  kmswebrtcrtcpmuxconnection.c
  kmswebrtcbundleconnection.c
  kmswebrtcsctpconnection.c
  kmswebrtctransportsrcnice.c
  kmswebrtctransportsinknice.c
  kmswebrtctransportsrc.c
  kmswebrtctransportsink.c
  kmswebrtctransport.c
  kmswebrtcsession.c
  kmswebrtcendpoint.c
  ${KMS_ICE_SOURCES}
)

set(KMS_WEBRTC_HEADERS
  kmswebrtcbaseconnection.h
  kmswebrtcconnection.h
  kmswebrtcrtcpmuxconnection.h
  kmswebrtcbundleconnection.h
  kmswebrtcsctpconnection.h
  kmswebrtctransportsrc.h
  kmswebrtctransportsink.h
  kmswebrtctransportsrcnice.h
  kmswebrtctransportsinknice.h
  kmswebrtctransport.h
  kmswebrtcsession.h
  kmswebrtcendpoint.h
  ${KMS_ICE_HEADERS}
)

add_glib_marshal(KMS_WEBRTC_SOURCES KMS_WEBRTC_HEADERS kms-webrtc-marshal __kms_webrtc_marshal)

add_library(kmswebrtcendpoint SHARED ${KMS_WEBRTC_SOURCES} ${KMS_WEBRTC_HEADERS})
if(SANITIZERS_ENABLED)
  add_sanitizers(kmswebrtcendpoint)
endif()

add_dependencies(kmswebrtcendpoint rtcpdemux)

target_link_libraries(kmswebrtcendpoint
  webrtcdataproto
  ${KmsGstCommons_LIBRARIES}
  ${gstreamer-1.0_LIBRARIES}
  ${gstreamer-base-1.0_LIBRARIES}
  ${gstreamer-pbutils-1.0_LIBRARIES}
  ${nice_LIBRARIES}
  ${openssl_LIBRARIES}
)

set_property (TARGET kmswebrtcendpoint
  PROPERTY INCLUDE_DIRECTORIES
    ${CMAKE_CURRENT_BINARY_DIR}
    ${CMAKE_CURRENT_BINARY_DIR}/../../..
    ${KmsGstCommons_INCLUDE_DIRS}
    ${gstreamer-1.0_INCLUDE_DIRS}
    ${gstreamer-sctp-1.0_INCLUDE_DIRS}
    ${nice_INCLUDE_DIRS}
    ${openssl_INCLUDE_DIRS}
)

set_target_properties(kmswebrtcendpoint PROPERTIES PUBLIC_HEADER "${KMS_WEBRTC_HEADERS}")
set_target_properties(kmswebrtcendpoint PROPERTIES VERSION ${PROJECT_VERSION} SOVERSION ${PROJECT_VERSION_MAJOR})

install(
  TARGETS kmswebrtcendpoint
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
  LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
  ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
  PUBLIC_HEADER DESTINATION ${INCLUDE_PREFIX}
)

foreach (HEADER ${KMS_WEBRTC_HEADERS})
  list (APPEND FIND_HEADERS webrtcendpoint/${HEADER})
endforeach ()

set (REQUIRED_LIBS
  "nice ${NICE_REQUIRED}"
)

configure_file(FindKmsWebRtcEndpointLib.cmake.in
  ${PROJECT_BINARY_DIR}/FindKmsWebRtcEndpointLib.cmake
  @ONLY
)
install(
  FILES ${PROJECT_BINARY_DIR}/FindKmsWebRtcEndpointLib.cmake
  DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/cmake/Kurento
)

add_library(webrtcendpoint MODULE kmswebrtc.c)
if(SANITIZERS_ENABLED)
  add_sanitizers(webrtcendpoint)
endif()

set_property (TARGET webrtcendpoint
  PROPERTY INCLUDE_DIRECTORIES
    ${CMAKE_CURRENT_BINARY_DIR}/../../..
    ${KmsGstCommons_INCLUDE_DIRS}
    ${gstreamer-1.0_INCLUDE_DIRS}
    ${gstreamer-sctp-1.0_INCLUDE_DIRS}
)

target_link_libraries(webrtcendpoint
  kmswebrtcendpoint
)

install(
  TARGETS webrtcendpoint
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
  LIBRARY DESTINATION ${CMAKE_INSTALL_GST_PLUGINS_DIR}
  ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
)
