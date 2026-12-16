$NetBSD: patch-interface_vchiq__arm_vchiq__lib.c,v 1.1 2016/11/01 16:45:28 skrll Exp $

Do not shadow the file-scope vchiq_lib_mutex with a function-local static.

alloc_msgbuf() and free_msgbuf() protect the list of free message buffers
with the file-scope vchiq_lib_mutex, but vcos_mutex_create() was called on a
function-local static of the same name in vchiq_lib_init(), so the file-scope
mutex stayed zero-filled.  A zero-filled mutex happens to work on Linux, but
on NetBSD pthread_mutex_lock() rejects it (no magic number) with EINVAL and
locks nothing.  The free list was then corrupted by concurrent threads, which
crashed (SIGSEGV in alloc_msgbuf) or hung programs using OpenMAX IL.

--- interface/vchiq_arm/vchiq_lib.c.orig	2016-11-01 11:24:50.000000000 +0000
+++ interface/vchiq_arm/vchiq_lib.c
@@ -1426,7 +1426,6 @@
 vchiq_lib_init(const int dev_vchiq_fd)
 {
    static int mutex_initialised = 0;
-   static VCOS_MUTEX_T vchiq_lib_mutex;
    VCHIQ_INSTANCE_T instance = &vchiq_instance;
 
    vcos_global_lock();
@@ -1526,7 +1525,7 @@ completion_thread(void *arg)
 
    while (1)
    {
-      int count, i;
+      int ret, i;
 
       while ((unsigned int)args.msgbufcount < vcos_countof(msgbufs))
       {
