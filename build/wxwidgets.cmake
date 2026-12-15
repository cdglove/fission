# Copyright (c) 2026 Christopher Glover. All Rights Reserved.
#
# Licensed under the Apache License, Version 2.0 (the "License"); you may not
# use this file except in compliance with the License. You may obtain a copy of
# the License at
#
# http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS, WITHOUT
# WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied. See the
# License for the specific language governing permissions and limitations under
# the License.

# Only enable the parts of wxWidgets that fission-wx actually uses.
# Note: Cache docstrings must be non-empty because wxWidgets'
# wx_option_force_value passes HELPSTRING unquoted to set(... CACHE ... FORCE).
set(wxBUILD_COMPATIBILITY "NONE" CACHE STRING "Fission" FORCE)
set(wxBUILD_DEBUG_LEVEL "0" CACHE STRING "Fission" FORCE)
set(wxBUILD_LOCALES "OFF" CACHE STRING "Fission" FORCE)
set(wxUSE_SECRETSTORE "OFF" CACHE STRING "Fission" FORCE)
if(NOT WIN32)
  set(wxUSE_UNICODE_UTF8 ON CACHE BOOL "Fission" FORCE)
  set(wxUSE_UTF8_LOCALE_ONLY ON CACHE BOOL "Fission" FORCE)
endif()

set(FISSION_WX_DISABLED_LIBS
    wxUSE_EXPAT
    wxUSE_LIBJPEG
    wxUSE_LIBTIFF
    wxUSE_LIBWEBP
    wxUSE_LUNASVG
    wxUSE_NANOSVG
    wxUSE_REGEX)
if(APPLE OR WIN32)
  # GTK decodes embedded PNG window icons via libpng; macOS and Windows use
  # bundle/resource icons.
  list(APPEND FISSION_WX_DISABLED_LIBS wxUSE_LIBPNG wxUSE_ZLIB)
endif()
foreach(opt IN LISTS FISSION_WX_DISABLED_LIBS)
  set(${opt} "OFF" CACHE STRING "Fission" FORCE)
endforeach()

set(FISSION_WX_DISABLED_OPTIONS
    wxBUILD_INSTALL
    wxBUILD_SHARED
    # Non-GUI features
    wxUSE_ANY
    wxUSE_APPLE_IEEE
    wxUSE_ARCHIVE_STREAMS
    wxUSE_BASE64
    wxUSE_DEBUGREPORT
    wxUSE_DIALUP_MANAGER
    wxUSE_DYNAMIC_LOADER
    wxUSE_EXTENDED_RTTI
    wxUSE_FILESYSTEM
    wxUSE_FILE_HISTORY
    wxUSE_FONTENUM
    wxUSE_FONTMAP
    wxUSE_FSWATCHER
    wxUSE_FS_ARCHIVE
    wxUSE_FS_INET
    wxUSE_FS_ZIP
    wxUSE_FSVOLUME
    wxUSE_IPC
    wxUSE_IPV6
    wxUSE_LIBLZMA
    wxUSE_ON_FATAL_EXCEPTION
    wxUSE_PRINTF_POS_PARAMS
    wxUSE_PROTOCOL
    wxUSE_PROTOCOL_FILE
    wxUSE_PROTOCOL_FTP
    wxUSE_PROTOCOL_HTTP
    wxUSE_SNGLINST_CHECKER
    wxUSE_SOCKETS
    wxUSE_SOUND
    wxUSE_SPELLCHECK
    wxUSE_STACKWALKER
    wxUSE_STD_IOSTREAM
    wxUSE_STOPWATCH
    wxUSE_SYSTEM_OPTIONS
    wxUSE_TARSTREAM
    wxUSE_UNSAFE_WXSTRING_CONV
    wxUSE_URL
    wxUSE_WEBREQUEST
    wxUSE_XLOCALE
    wxUSE_XML
    wxUSE_ZIPSTREAM
    # Large GUI subsystems
    wxUSE_AFM_FOR_POSTSCRIPT
    wxUSE_AUI
    wxUSE_CONSTRAINTS
    wxUSE_DOC_VIEW_ARCHITECTURE
    wxUSE_DRAG_AND_DROP
    wxUSE_HELP
    wxUSE_HTML
    wxUSE_LOGGUI
    wxUSE_LOGWINDOW
    wxUSE_LOG_DIALOG
    wxUSE_MDI
    wxUSE_MDI_ARCHITECTURE
    wxUSE_MEDIACTRL
    wxUSE_MS_HTML_HELP
    wxUSE_OPENGL
    wxUSE_POSTSCRIPT
    wxUSE_PRINTING_ARCHITECTURE
    wxUSE_PROPGRID
    wxUSE_RIBBON
    wxUSE_RICHTEXT
    wxUSE_STC
    wxUSE_SVG
    wxUSE_WEBVIEW
    wxUSE_WXHTML_HELP
    wxUSE_XRC
    # Unused controls, dialogs, and art/image formats
    wxUSE_ACTIVITYINDICATOR
    wxUSE_ADDREMOVECTRL
    wxUSE_ANIMATIONCTRL
    wxUSE_ARTPROVIDER_STD
    wxUSE_ARTPROVIDER_TANGO
    wxUSE_BANNERWINDOW
    wxUSE_BITMAPCOMBOBOX
    wxUSE_BUSYINFO
    wxUSE_CALENDARCTRL
    wxUSE_CARET
    wxUSE_CHOICEBOOK
    wxUSE_CHOICEDLG
    wxUSE_COLOURDLG
    wxUSE_COLOURPICKERCTRL
    wxUSE_COMBOCTRL
    wxUSE_COMMANDLINKBUTTON
    wxUSE_CREDENTIALDLG
    wxUSE_DATAVIEWCTRL
    wxUSE_DATEPICKCTRL
    wxUSE_DC_TRANSFORM_MATRIX
    wxUSE_DETECT_SM
    wxUSE_DIRDLG
    wxUSE_DIRPICKERCTRL
    wxUSE_DRAGIMAGE
    wxUSE_EDITABLELISTBOX
    wxUSE_FILECTRL
    wxUSE_FILEPICKERCTRL
    wxUSE_FINDREPLDLG
    wxUSE_FONTDLG
    wxUSE_FONTPICKERCTRL
    wxUSE_GAUGE
    wxUSE_GIF
    wxUSE_GRID
    wxUSE_HEADERCTRL
    wxUSE_HOTKEY
    wxUSE_HYPERLINKCTRL
    wxUSE_IFF
    wxUSE_INFOBAR
    wxUSE_JOYSTICK
    wxUSE_LISTBOOK
    wxUSE_MARKUP
    wxUSE_METAFILE
    wxUSE_MINIFRAME
    wxUSE_NATIVE_DATAVIEWCTRL
    wxUSE_NOTIFICATION_MESSAGE
    wxUSE_NUMBERDLG
    wxUSE_ODCOMBOBOX
    wxUSE_PALETTE
    wxUSE_PCX
    wxUSE_PNM
    wxUSE_POPUPWIN
    wxUSE_PREFERENCES_EDITOR
    wxUSE_PRIVATE_FONTS
    wxUSE_PROGRESSDLG
    wxUSE_RADIOBOX
    wxUSE_RICHMSGDLG
    wxUSE_RICHTOOLTIP
    wxUSE_SASH
    wxUSE_SEARCHCTRL
    wxUSE_SLIDER
    wxUSE_SPINBTN
    wxUSE_SPINCTRL
    wxUSE_SPLASH
    wxUSE_SPLINES
    wxUSE_SPLITTER
    wxUSE_STARTUP_TIPS
    wxUSE_STATBOX
    wxUSE_TASKBARBUTTON
    wxUSE_TASKBARICON
    wxUSE_TEXTDLG
    wxUSE_TGA
    wxUSE_TIMEPICKCTRL
    wxUSE_TIPWINDOW
    wxUSE_TOGGLEBTN
    wxUSE_TOOLBAR
    wxUSE_TOOLBAR_NATIVE
    wxUSE_TOOLBOOK
    wxUSE_TREEBOOK
    wxUSE_TREELISTCTRL
    wxUSE_UIACTIONSIMULATOR
    wxUSE_VALIDATORS
    wxUSE_WIZARDDLG
    wxUSE_XPM)

# wxBitmapBundle unconditionally declares overloads taking wxImage,
# dobjcmn.cpp requires wxStreams (which in wfstream.h requires wxFFile),
# and wx/unix/apptrait.h requires wxUSE_CONSOLE_EVENTLOOP.
set(wxUSE_IMAGE ON CACHE BOOL "Fission" FORCE)
set(wxUSE_STREAMS ON CACHE BOOL "Fission" FORCE)
set(wxUSE_FFILE ON CACHE BOOL "Fission" FORCE)
set(wxUSE_CONSOLE_EVENTLOOP ON CACHE BOOL "Fission" FORCE)
if(APPLE)
  # src/osx/cocoa/window.mm references wxComboBox and wxRadioButton without
  # checking their wxUSE_* guards.
  set(wxUSE_COMBOBOX ON CACHE BOOL "Fission" FORCE)
  set(wxUSE_RADIOBTN ON CACHE BOOL "Fission" FORCE)
  # macOS uses CoreFoundation for charset conversion, so libiconv isn't needed.
  list(APPEND FISSION_WX_DISABLED_OPTIONS wxUSE_LIBICONV)
else()
  list(APPEND FISSION_WX_DISABLED_OPTIONS wxUSE_COMBOBOX wxUSE_RADIOBTN)
endif()

if(WIN32)
  # MSW's init.cmake enables wxUSE_OLE_AUTOMATION whenever wxUSE_OLE is on
  # (requiring wxUSE_VARIANT), and src/msw/anybutton.cpp includes wx/bmpbuttn.h
  # for wxButton when wxBUILD_PRECOMP is off.
  set(wxUSE_BMPBUTTON ON CACHE BOOL "Fission" FORCE)
  set(wxUSE_VARIANT ON CACHE BOOL "Fission" FORCE)
  list(
    APPEND
    FISSION_WX_DISABLED_OPTIONS
    wxUSE_ACTIVEX
    wxUSE_CRASHREPORT
    wxUSE_DBGHELP
    wxUSE_GRAPHICS_CONTEXT
    wxUSE_GRAPHICS_DIRECT2D
    wxUSE_INICONF
    wxUSE_NATIVE_PROGRESSDLG
    wxUSE_POSTSCRIPT_ARCHITECTURE_IN_MSW
    wxUSE_TASKBARICON_BALLOONS
    wxUSE_WEBVIEW_EDGE
    wxUSE_WEBVIEW_IE
    wxUSE_WINRT)
else()
  # Needed on Windows for wxFileIconsTable, .ico resources, the generic About
  # dialog's licence pane, OLE automation, and PCH-off button compilation.
  list(
    APPEND
    FISSION_WX_DISABLED_OPTIONS
    wxUSE_BMPBUTTON
    wxUSE_COLLPANE
    wxUSE_DYNLIB_CLASS
    wxUSE_FILEDLG
    wxUSE_ICO_CUR
    wxUSE_MIMETYPE
    wxUSE_STATBMP
    wxUSE_STATLINE
    wxUSE_TREECTRL
    wxUSE_VARIANT)
  if(UNIX)
    list(
      APPEND
      FISSION_WX_DISABLED_OPTIONS
      wxUSE_APPINDICATOR
      wxUSE_GLCANVAS_EGL
      wxUSE_GTKPRINT
      wxUSE_LIBGNOMEVFS
      wxUSE_LIBMSPACK
      wxUSE_LIBNOTIFY
      wxUSE_LIBSDL
      wxUSE_XTEST)
    if(NOT APPLE AND NOT CYGWIN)
      list(APPEND FISSION_WX_DISABLED_OPTIONS wxBUILD_ELF_SYMVER)
    endif()
  endif()
endif()

foreach(opt IN LISTS FISSION_WX_DISABLED_OPTIONS)
  set(${opt} OFF CACHE BOOL "Fission" FORCE)
endforeach()

unset(FISSION_WX_DISABLED_LIBS)
unset(FISSION_WX_DISABLED_OPTIONS)
