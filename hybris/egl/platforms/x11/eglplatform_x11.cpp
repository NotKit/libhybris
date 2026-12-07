/****************************************************************************************
**
** Copyright (C) 2013 Jolla Ltd.
** Contact: Carsten Munk <carsten.munk@jollamobile.com>
** All rights reserved.
**
** This file is part of X11 enablement for libhybris
**
** You may use this file under the terms of the GNU Lesser General
** Public License version 2.1 as published by the Free Software Foundation
** and appearing in the file license.lgpl included in the packaging
** of this file.
**
** This library is free software; you can redistribute it and/or
** modify it under the terms of the GNU Lesser General Public
** License version 2.1 as published by the Free Software Foundation
** and appearing in the file license.lgpl included in the packaging
** of this file.
**
** This library is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
** Lesser General Public License for more details.
**
****************************************************************************************/

#include <android-config.h>
#include <ws.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
extern "C" {
#include <eglplatformcommon.h>
};
#include <eglhybris.h>

#include <EGL/eglext.h>

#include <hybris/gralloc/gralloc.h>
#include "x11_window.h"
#include "logging.h"

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include "xcb_drihybris.h"

static EGLBoolean (*_eglGetConfigAttrib)(EGLDisplay dpy, EGLConfig config, EGLint attribute, EGLint *value) = NULL;

struct X11Display {
	_EGLDisplay base;
	Display *xl_display;
	bool owns_connection;
	bool have_drihybris;
};

extern "C" void x11ws_init_module(struct ws_egl_interface *egl_iface)
{
	hybris_gralloc_initialize(0);
	eglplatformcommon_init(egl_iface);
}

extern "C" _EGLDisplay *x11ws_GetDisplay(EGLNativeDisplayType display)
{
	X11Display *xdpy = new X11Display;
	xdpy->xl_display = (Display *)display;
	xdpy->owns_connection = false;
	xdpy->have_drihybris = false;

	if (!xdpy->xl_display) {
		xdpy->xl_display = XOpenDisplay(NULL);
		if (!xdpy->xl_display) {
			HYBRIS_ERROR("Failed to open the default X display");
			delete xdpy;
			return NULL;
		}
		xdpy->owns_connection = true;
	}

	xcb_connection_t *conn = XGetXCBConnection(xdpy->xl_display);
	const xcb_query_extension_reply_t *extension =
		xcb_get_extension_data(conn, &xcb_drihybris_id);
	xdpy->have_drihybris = extension && extension->present;

	return &xdpy->base;
}

extern "C" void x11ws_releaseDisplay(_EGLDisplay *dpy)
{
	X11Display *xdpy = (X11Display *)dpy;
	if (xdpy->owns_connection)
		XCloseDisplay(xdpy->xl_display);
	delete xdpy;
}

extern "C" EGLNativeWindowType x11ws_CreateWindow(EGLNativeWindowType win, _EGLDisplay *display)
{
	Window xlib_window = (Window) win;
	X11Display *xdpy = (X11Display *)display;

	if (win == 0 || xdpy->xl_display == 0) {
		HYBRIS_ERROR("Running with EGL_PLATFORM=x11 without X server is not possible");
		HYBRIS_ERROR("If you want to run a standlone EGL client do it like this:");
		HYBRIS_ERROR(" $ export EGL_PLATFORM=null");
		HYBRIS_ERROR(" $ test_glevs2");
		abort();
	}

	X11NativeWindow *window = new X11NativeWindow(xdpy->xl_display, xlib_window,
	                                              xdpy->have_drihybris);
	window->common.incRef(&window->common);
	return (EGLNativeWindowType) static_cast<struct ANativeWindow *>(window);
}

extern "C" void x11ws_DestroyWindow(EGLNativeWindowType win)
{
	X11NativeWindow *window = static_cast<X11NativeWindow *>((struct ANativeWindow *)win);
	window->common.decRef(&window->common);
}

extern "C" __eglMustCastToProperFunctionPointerType x11ws_eglGetProcAddress(const char *procname)
{
	return eglplatformcommon_eglGetProcAddress(procname);
}

extern "C" void x11ws_passthroughImageKHR(EGLContext *ctx, EGLenum *target, EGLClientBuffer *buffer, const EGLint **attrib_list)
{
	eglplatformcommon_passthroughImageKHR(ctx, target, buffer, attrib_list);
}

extern "C" const char *x11ws_eglQueryString(EGLDisplay dpy, EGLint name, const char *(*real_eglQueryString)(EGLDisplay dpy, EGLint name))
{
	const char *ret = eglplatformcommon_eglQueryString(dpy, name, real_eglQueryString);
	if (ret && name == EGL_EXTENSIONS && !strstr(ret, "EGL_EXT_swap_buffers_with_damage"))
	{
		static char eglextensionsbuf[4096];
		int n = snprintf(eglextensionsbuf, sizeof(eglextensionsbuf), "%s %s", ret,
			"EGL_EXT_swap_buffers_with_damage");
		if (n > 0 && n < (int)sizeof(eglextensionsbuf))
			ret = eglextensionsbuf;
	}
	return ret;
}

extern "C" void x11ws_prepareSwap(EGLDisplay dpy, EGLNativeWindowType win, EGLint *damage_rects, EGLint damage_n_rects)
{
	X11NativeWindow *window = static_cast<X11NativeWindow *>((struct ANativeWindow *)win);
	window->prepareSwap(damage_rects, damage_n_rects);
}

extern "C" void x11ws_finishSwap(EGLDisplay dpy, EGLNativeWindowType win)
{
	X11NativeWindow *window = static_cast<X11NativeWindow *>((struct ANativeWindow *)win);
	window->finishSwap();
}

extern "C" void x11ws_setSwapInterval(EGLDisplay dpy, EGLNativeWindowType win, EGLint interval)
{
	X11NativeWindow *window = static_cast<X11NativeWindow *>((struct ANativeWindow *)win);
	window->setSwapInterval(interval);
}

/*
 * Android reports a HAL pixel format as EGL_NATIVE_VISUAL_ID; X11 clients
 * pass it to XCreateWindow, so hand out a TrueColor visual of matching depth.
 */
extern "C" EGLBoolean x11ws_eglGetConfigAttrib(struct _EGLDisplay *display, EGLConfig config, EGLint attribute, EGLint *value)
{
	if (attribute != EGL_NATIVE_VISUAL_ID)
		return EGL_FALSE;

	if (!_eglGetConfigAttrib)
		_eglGetConfigAttrib = (EGLBoolean (*)(EGLDisplay, EGLConfig, EGLint, EGLint *))
			hybris_android_egl_dlsym("eglGetConfigAttrib");

	EGLint alpha = 0;
	if (!_eglGetConfigAttrib ||
	    !(*_eglGetConfigAttrib)(display->dpy, config, EGL_ALPHA_SIZE, &alpha))
		return EGL_FALSE;

	X11Display *xdpy = (X11Display *)display;
	int screen = DefaultScreen(xdpy->xl_display);
	XVisualInfo visinfo;

	if (!XMatchVisualInfo(xdpy->xl_display, screen, alpha > 0 ? 32 : 24, TrueColor, &visinfo) &&
	    !XMatchVisualInfo(xdpy->xl_display, screen, 24, TrueColor, &visinfo))
		return EGL_FALSE;

	TRACE("alpha:%i visualid:0x%lx", alpha, visinfo.visualid);
	*value = visinfo.visualid;
	return EGL_TRUE;
}

struct ws_module ws_module_info = {
	x11ws_init_module,
	x11ws_GetDisplay,
	NULL, /* Terminate: nothing is set up per eglInitialize */
	x11ws_CreateWindow,
	x11ws_DestroyWindow,
	x11ws_eglGetProcAddress,
	x11ws_passthroughImageKHR,
	x11ws_eglQueryString,
	x11ws_prepareSwap,
	x11ws_finishSwap,
	x11ws_setSwapInterval,
	x11ws_releaseDisplay,
	NULL, /* eglInitialized */
	x11ws_eglGetConfigAttrib,
};
