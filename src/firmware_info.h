#ifndef GL_FIRMWARE_INFO_H
#define GL_FIRMWARE_INFO_H

/* Release metadata, shared by USB boot logging and standard Zigbee Basic.
 * APP_REVISION is the one-byte ZCL ApplicationVersion, not a patch number.
 * Comment/documentation-only changes do not require changing these values. */
#define GL_FIRMWARE_VERSION "1.0"
#define GL_FIRMWARE_RELEASE_DATE "20261202"
#define GL_FIRMWARE_APP_REVISION 81

/* Short suffixes fit the SDK Basic string buffer. The packager checks this
 * embedded identity in the UF2, rather than trusting its output filename. */
#if defined(CONFIG_GLADE_MX1508)
#define GL_FIRMWARE_BACKEND "-mx"
#else
#define GL_FIRMWARE_BACKEND "-oem"
#endif

#if defined(CONFIG_GLADE_NO_RADIO_DIAGNOSTIC)
#define GL_FIRMWARE_BUILD_ID GL_FIRMWARE_VERSION GL_FIRMWARE_BACKEND "-norad"
#elif defined(CONFIG_GLADE_AWAKE_DIAGNOSTIC)
#define GL_FIRMWARE_BUILD_ID GL_FIRMWARE_VERSION GL_FIRMWARE_BACKEND "-awake"
#elif defined(CONFIG_LOG_BACKEND_RTT)
#define GL_FIRMWARE_BUILD_ID GL_FIRMWARE_VERSION GL_FIRMWARE_BACKEND "-rtt"
#elif defined(CONFIG_USB_DEVICE_STACK_NEXT) && defined(CONFIG_LOG)
#define GL_FIRMWARE_BUILD_ID GL_FIRMWARE_VERSION GL_FIRMWARE_BACKEND "-usb"
#else
#define GL_FIRMWARE_BUILD_ID GL_FIRMWARE_VERSION GL_FIRMWARE_BACKEND "-prod"
#endif

#endif
