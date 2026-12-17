$NetBSD$

Include <libgen.h> for basename(); gcc 14 rejects the implicit declaration.

--- host_applications/linux/apps/raspicam/RaspiVidYUV.c.orig	2026-12-14 21:36:14.805536017 +0900
+++ host_applications/linux/apps/raspicam/RaspiVidYUV.c	2026-12-14 21:36:48.190635392 +0900
@@ -57,6 +57,7 @@
 #include <string.h>
 #include <memory.h>
 #include <sysexits.h>
+#include <libgen.h>
 
 #define VERSION_STRING "v1.3.12"
 
