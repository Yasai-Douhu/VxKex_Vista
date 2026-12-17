///////////////////////////////////////////////////////////////////////////////
//
// Module Name:
//
//     win7user.c
//
// Abstract:
//
//     Windows 7 USER32 functions which do not exist on NT 6.0. KxUser used to
//     forward these to user32, which makes GetProcAddress fail with
//     ERROR_PROC_NOT_FOUND on Vista. Chromium/Electron delay-load handlers
//     treat that as fatal (e.g. SetWindowDisplayAffinity in VS Code).
//
//     Display affinity, gestures and display configuration are not supported
//     by the Vista window manager, so those report "not supported" without
//     pretending that the feature took effect.
//
///////////////////////////////////////////////////////////////////////////////

#include "buildcfg.h"
#include "kxuserp.h"

#define KX_WDA_NONE 0x00000000

// buildcfg.h excludes the window style and menu sections of winuser.h.
#ifndef WS_CHILD
#  define WS_CHILD 0x40000000L
#endif
#ifndef TPM_CENTERALIGN
#  define TPM_CENTERALIGN	0x0004L
#  define TPM_RIGHTALIGN	0x0008L
#  define TPM_VCENTERALIGN	0x0010L
#  define TPM_BOTTOMALIGN	0x0020L
#  define TPM_VERTICAL		0x0040L
#endif

BOOL WINAPI SetWindowDisplayAffinity(
	IN	HWND	Window,
	IN	DWORD	Affinity)
{
	if (!IsWindow(Window)) {
		RtlSetLastWin32Error(ERROR_INVALID_WINDOW_HANDLE);
		return FALSE;
	}

	if (Affinity == KX_WDA_NONE) {
		// Already the only state Vista can provide.
		return TRUE;
	}

	RtlSetLastWin32Error(ERROR_NOT_SUPPORTED);
	return FALSE;
}

BOOL WINAPI GetWindowDisplayAffinity(
	IN	HWND	Window,
	OUT	PDWORD	Affinity)
{
	if (!IsWindow(Window)) {
		RtlSetLastWin32Error(ERROR_INVALID_WINDOW_HANDLE);
		return FALSE;
	}

	if (Affinity == NULL) {
		RtlSetLastWin32Error(ERROR_INVALID_PARAMETER);
		return FALSE;
	}

	*Affinity = KX_WDA_NONE;
	return TRUE;
}

//
// Gestures (WM_GESTURE) are never generated on NT 6.0, so there is never a
// valid gesture info handle.
//

BOOL WINAPI GetGestureInfo(
	IN	HGESTUREINFO	GestureInfoHandle,
	OUT	PGESTUREINFO	GestureInfo)
{
	UNREFERENCED_PARAMETER(GestureInfoHandle);
	UNREFERENCED_PARAMETER(GestureInfo);
	RtlSetLastWin32Error(ERROR_INVALID_HANDLE);
	return FALSE;
}

BOOL WINAPI GetGestureExtraArgs(
	IN	HGESTUREINFO	GestureInfoHandle,
	IN	UINT	ExtraArgsSize,
	OUT	PBYTE	ExtraArgs)
{
	UNREFERENCED_PARAMETER(GestureInfoHandle);
	UNREFERENCED_PARAMETER(ExtraArgsSize);
	UNREFERENCED_PARAMETER(ExtraArgs);
	RtlSetLastWin32Error(ERROR_INVALID_HANDLE);
	return FALSE;
}

BOOL WINAPI CloseGestureInfoHandle(
	IN	HGESTUREINFO	GestureInfoHandle)
{
	UNREFERENCED_PARAMETER(GestureInfoHandle);
	RtlSetLastWin32Error(ERROR_INVALID_HANDLE);
	return FALSE;
}

BOOL WINAPI SetGestureConfig(
	IN	HWND	Window,
	IN	DWORD	Reserved,
	IN	UINT	Ids,
	IN	PGESTURECONFIG	GestureConfig,
	IN	UINT	Size)
{
	UNREFERENCED_PARAMETER(Reserved);
	UNREFERENCED_PARAMETER(Ids);
	UNREFERENCED_PARAMETER(GestureConfig);
	UNREFERENCED_PARAMETER(Size);

	if (!IsWindow(Window)) {
		RtlSetLastWin32Error(ERROR_INVALID_WINDOW_HANDLE);
		return FALSE;
	}

	RtlSetLastWin32Error(ERROR_NOT_SUPPORTED);
	return FALSE;
}

BOOL WINAPI GetGestureConfig(
	IN		HWND	Window,
	IN		DWORD	Reserved,
	IN		DWORD	Flags,
	IN OUT	PUINT	Ids,
	OUT		PGESTURECONFIG	GestureConfig,
	IN		UINT	Size)
{
	UNREFERENCED_PARAMETER(Reserved);
	UNREFERENCED_PARAMETER(Flags);
	UNREFERENCED_PARAMETER(Ids);
	UNREFERENCED_PARAMETER(GestureConfig);
	UNREFERENCED_PARAMETER(Size);

	if (!IsWindow(Window)) {
		RtlSetLastWin32Error(ERROR_INVALID_WINDOW_HANDLE);
		return FALSE;
	}

	RtlSetLastWin32Error(ERROR_NOT_SUPPORTED);
	return FALSE;
}

BOOL WINAPI IsTopLevelWindow(
	IN	HWND	Window)
{
	if (!IsWindow(Window)) {
		return FALSE;
	}

	return !(GetWindowLongPtrW(Window, GWL_STYLE) & WS_CHILD);
}

HWND WINAPI GetTopLevelWindow(
	IN	HWND	Window)
{
	if (!IsWindow(Window)) {
		return NULL;
	}

	return GetAncestor(Window, GA_ROOT);
}

LONG WINAPI SetDisplayConfig(
	IN	UINT32	NumPathArrayElements,
	IN	DISPLAYCONFIG_PATH_INFO	*PathArray OPTIONAL,
	IN	UINT32	NumModeInfoArrayElements,
	IN	DISPLAYCONFIG_MODE_INFO	*ModeInfoArray OPTIONAL,
	IN	UINT32	Flags)
{
	UNREFERENCED_PARAMETER(NumPathArrayElements);
	UNREFERENCED_PARAMETER(PathArray);
	UNREFERENCED_PARAMETER(NumModeInfoArrayElements);
	UNREFERENCED_PARAMETER(ModeInfoArray);
	UNREFERENCED_PARAMETER(Flags);

	return ERROR_NOT_SUPPORTED;
}

//
// Position a popup of the given size next to an anchor point, keeping it
// within the work area of the anchor's monitor. Implements the documented
// TPM_* alignment flags and flipping behaviour.
//

#ifndef TPM_WORKAREA
#  define TPM_WORKAREA 0x10000L
#endif

BOOL WINAPI CalculatePopupWindowPosition(
	IN	CONST POINT	*AnchorPoint,
	IN	CONST SIZE	*WindowSize,
	IN	UINT		Flags,
	IN	RECT		*ExcludeRect OPTIONAL,
	OUT	RECT		*PopupWindowPosition)
{
	HMONITOR Monitor;
	MONITORINFO MonitorInfo;
	RECT Bounds;
	LONG X;
	LONG Y;
	LONG Width;
	LONG Height;

	if (!AnchorPoint || !WindowSize || !PopupWindowPosition) {
		RtlSetLastWin32Error(ERROR_INVALID_PARAMETER);
		return FALSE;
	}

	Width = WindowSize->cx;
	Height = WindowSize->cy;

	Monitor = MonitorFromPoint(*AnchorPoint, MONITOR_DEFAULTTONEAREST);
	MonitorInfo.cbSize = sizeof(MonitorInfo);

	if (!GetMonitorInfoW(Monitor, &MonitorInfo)) {
		return FALSE;
	}

	Bounds = (Flags & TPM_WORKAREA) ? MonitorInfo.rcWork : MonitorInfo.rcMonitor;

	if (Flags & TPM_CENTERALIGN) {
		X = AnchorPoint->x - Width / 2;
	} else if (Flags & TPM_RIGHTALIGN) {
		X = AnchorPoint->x - Width;
	} else {
		X = AnchorPoint->x;
	}

	if (Flags & TPM_VCENTERALIGN) {
		Y = AnchorPoint->y - Height / 2;
	} else if (Flags & TPM_BOTTOMALIGN) {
		Y = AnchorPoint->y - Height;
	} else {
		Y = AnchorPoint->y;
	}

	// Flip to the other side of the anchor when the popup would leave the
	// monitor, then clamp.
	if (X + Width > Bounds.right) {
		X = AnchorPoint->x - Width;
	}

	if (X < Bounds.left) {
		X = Bounds.left;
	}

	if (Y + Height > Bounds.bottom) {
		Y = AnchorPoint->y - Height;
	}

	if (Y < Bounds.top) {
		Y = Bounds.top;
	}

	if (ExcludeRect && !(Flags & TPM_VERTICAL)) {
		RECT Popup;
		RECT Intersection;

		SetRect(&Popup, X, Y, X + Width, Y + Height);

		if (IntersectRect(&Intersection, &Popup, ExcludeRect)) {
			if (ExcludeRect->right + Width <= Bounds.right) {
				X = ExcludeRect->right;
			} else if (ExcludeRect->left - Width >= Bounds.left) {
				X = ExcludeRect->left - Width;
			}
		}
	} else if (ExcludeRect) {
		RECT Popup;
		RECT Intersection;

		SetRect(&Popup, X, Y, X + Width, Y + Height);

		if (IntersectRect(&Intersection, &Popup, ExcludeRect)) {
			if (ExcludeRect->bottom + Height <= Bounds.bottom) {
				Y = ExcludeRect->bottom;
			} else if (ExcludeRect->top - Height >= Bounds.top) {
				Y = ExcludeRect->top - Height;
			}
		}
	}

	SetRect(PopupWindowPosition, X, Y, X + Width, Y + Height);
	return TRUE;
}
