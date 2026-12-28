/*
 * Computer Management - resource identifiers
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#ifndef __COMPMGMT_RESOURCE_H
#define __COMPMGMT_RESOURCE_H

#define IDM_MAIN                100

#define IDS_APPNAME             1
#define IDS_ROOT                2
#define IDS_COL_NAME            3
#define IDS_COL_DESCRIPTION     4
#define IDS_NO_DEVMGR           5
#define IDS_ABOUT_TEXT          6
#define IDS_NOT_AVAILABLE       7
/* the consoles of a single snap-in: the root of the tree, the About command */
#define IDS_SVC_ROOT            8
#define IDS_SVC_ABOUT           9
#define IDS_LUG_ROOT            10
#define IDS_LUG_ABOUT           11
/* the nodes, in the order of the node table: name, description, and for the grayed ones the reason */
#define IDS_NODE_BASE           100
#define IDS_DESC_BASE           200
#define IDS_REASON_BASE         300

#define IDM_REFRESH             1000
#define IDM_PROPERTIES          1001
#define IDM_EXPORT              1002
#define IDM_HELP_TOPICS         1003
#define IDM_ABOUT               1004
#define IDM_EXIT                1005
#define IDM_VIEW_LARGE          1010
#define IDM_VIEW_SMALL          1011
#define IDM_VIEW_LIST           1012
#define IDM_VIEW_DETAIL         1013
#define IDM_DM_BY_TYPE          1020
#define IDM_DM_BY_CONNECTION    1021
#define IDM_DM_RES_BY_TYPE      1022
#define IDM_DM_RES_BY_CONNECTION 1023
#define IDM_DM_SHOW_HIDDEN      1024
#define IDM_DM_SCAN             1025

/* the Services node */
#define IDM_SVC_START           1030
#define IDM_SVC_STOP            1031
#define IDM_SVC_PAUSE           1032
#define IDM_SVC_RESUME          1033
#define IDM_SVC_RESTART         1034
#define IDM_SVC_PROPERTIES      1035

#define IDD_SVC_GENERAL         200
#define IDD_SVC_LOGON           201
#define IDD_SVC_RECOVERY        202
#define IDD_SVC_DEPENDENCIES    203

#define IDC_SVC_NAME            300
#define IDC_SVC_DISPLAY         301
#define IDC_SVC_DESCRIPTION     302
#define IDC_SVC_PATH            303
#define IDC_SVC_STARTUP         304
#define IDC_SVC_STATUS          305
#define IDC_SVC_START           306
#define IDC_SVC_STOP            307
#define IDC_SVC_PAUSE           308
#define IDC_SVC_RESUME          309
#define IDC_SVC_ACCOUNT         310
#define IDC_SVC_DEPENDS_ON      311
#define IDC_SVC_DEPENDENTS      312
#define IDC_SVC_NOTE            313
#define IDC_REC_FIRST           320
#define IDC_REC_SECOND          321
#define IDC_REC_THIRD           322
#define IDC_REC_RESET           323
#define IDC_REC_DELAY           324

#define IDS_COL_STATUS          20
#define IDS_COL_STARTUP         21
#define IDS_COL_LOGON           22
#define IDS_STATUS_STARTED      23
#define IDS_STATUS_PAUSED       24
#define IDS_STARTUP_AUTO        25
#define IDS_STARTUP_MANUAL      26
#define IDS_STARTUP_DISABLED    27
#define IDS_ASK_ELEVATE         28
#define IDS_ELEVATE_TITLE       29
#define IDS_SVC_PROPS_TITLE     30
#define IDS_SVC_ERROR           31
#define IDS_SVC_TIMEOUT         32
#define IDS_RECOVERY_NOTE       33
#define IDS_LOGON_NOTE          34
#define IDS_SVC_NO_DESCRIPTION  35
#define IDS_STARTUP_BOOT        36
#define IDS_STARTUP_SYSTEM      37
#define IDS_REC_NONE            60
#define IDS_REC_RESTART         61
#define IDS_REC_RUN             62
#define IDS_REC_REBOOT          63
#define IDS_REC_BAD_NUMBER      64

/* the Users and Groups nodes */
#define IDM_USR_NEW             1040
#define IDM_USR_DELETE          1041
#define IDM_USR_PASSWORD        1042
#define IDM_USR_PROPERTIES      1043

#define IDD_USR_NEW             210
#define IDD_USR_PASSWORD        211
#define IDD_USR_GENERAL         212
#define IDD_USR_MEMBEROF        213
#define IDD_GRP_PROPS           214

#define IDC_USR_NAME            330
#define IDC_USR_FULLNAME        331
#define IDC_USR_PW1             332
#define IDC_USR_PW2             333
#define IDC_USR_DISABLED        334
#define IDC_USR_CREATE          335
#define IDC_USR_NOTE            336
#define IDC_USR_GROUPS          337
#define IDC_USR_ADD             338
#define IDC_USR_REMOVE          339

#define IDS_USR_COL_FULLNAME    40
#define IDS_USR_ERROR           41
#define IDS_USR_DELETE_ASK      42
#define IDS_USR_DELETE_TITLE    43
#define IDS_USR_PW_MISMATCH     44
#define IDS_USR_NAME_EMPTY      45
#define IDS_USR_UNAVAILABLE     46
#define IDS_USR_PROPS_TITLE     47
#define IDS_USR_PW_TITLE        48
#define IDS_USR_PW_WARN         49
#define IDS_ERR_EXISTS          50
#define IDS_ERR_PWD_SHORT       51
#define IDS_ERR_NOT_FOUND       52
#define IDS_ERR_LAST_ADMIN      53
#define IDS_ERR_LOGGED_IN       54
#define IDS_ERR_UNREACHABLE     55
#define IDS_ERR_UNCERTAIN       56

#define IDI_COMPMGMT            1

/* Event Viewer (events.c, events.rc). Its strings are a table of their own: a block of 16 ids may be in one .rc only. */
#define IDM_EVT_OPEN            1050
#define IDM_EVT_SAVEAS          1051
#define IDM_EVT_NEWVIEW         1052
#define IDM_EVT_CLEAR           1053
#define IDM_EVT_DELETE          1054
#define IDM_EVT_CONNECT         1055
#define IDM_EVT_COLUMNS         1056
#define IDM_EVT_ALL             1057
#define IDM_EVT_FILTER          1058
#define IDM_EVT_NEWEST          1059
#define IDM_EVT_OLDEST          1060
#define IDM_EVT_FIND            1061
#define IDM_EVT_EVENT           1062
#define IDM_EVT_LOG             1063
#define IDM_EVT_ELEVATE         1064

#define IDD_EVT_EVENT           220
#define IDD_EVT_GENERAL         221
#define IDD_EVT_FILTER          222
#define IDD_EVT_FIND            223
#define IDD_EVT_COLUMNS         224

/* the five types are in the order of enum evt_type */
#define IDC_EVT_TYPE            400
#define IDC_EVT_SOURCE          405
#define IDC_EVT_CATEGORY        406
#define IDC_EVT_ID              407
#define IDC_EVT_USER            408
#define IDC_EVT_COMPUTER        409
#define IDC_EVT_FROM            410
#define IDC_EVT_FROM_DATE       411
#define IDC_EVT_FROM_TIME       412
#define IDC_EVT_TO              413
#define IDC_EVT_TO_DATE         414
#define IDC_EVT_TO_TIME         415
#define IDC_EVT_DEFAULTS        416
#define IDC_EVT_DESCRIPTION     417
#define IDC_EVT_FIND_UP         418
#define IDC_EVT_FIND_DOWN       419
#define IDC_EVT_DATE            420
#define IDC_EVT_TIME            421
#define IDC_EVT_TYPE_NAME       422
#define IDC_EVT_PREVIOUS        423
#define IDC_EVT_NEXT            424
#define IDC_EVT_COPY            425
#define IDC_EVT_BYTES           426
#define IDC_EVT_WORDS           427
#define IDC_EVT_DATA            428
#define IDC_EVT_DISPLAY         430
#define IDC_EVT_FILE            431
#define IDC_EVT_SIZE            432
#define IDC_EVT_CREATED         433
#define IDC_EVT_MODIFIED        434
#define IDC_EVT_ACCESSED        435
#define IDC_EVT_MAXSIZE         436
#define IDC_EVT_MAXSIZE_SPIN    437
#define IDC_EVT_AS_NEEDED       438
#define IDC_EVT_OLDER           439
#define IDC_EVT_DAYS            440
#define IDC_EVT_DAYS_SPIN       441
#define IDC_EVT_NEVER           442
#define IDC_EVT_CLEAR           443
#define IDC_EVT_HIDDEN          444
#define IDC_EVT_SHOWN           445
#define IDC_EVT_ADD             446
#define IDC_EVT_REMOVE          447
#define IDC_EVT_MOVE_UP         448
#define IDC_EVT_MOVE_DOWN       449

#define IDS_EVT_TITLE           2000
#define IDS_EVT_ROOT            2001
#define IDS_EVT_NONE            2002
#define IDS_EVT_NO_USER         2003
#define IDS_EVT_ALL             2004
#define IDS_EVT_COUNT           2005
#define IDS_EVT_COUNT_FILTERED  2006
#define IDS_EVT_READING         2007
#define IDS_EVT_NO_DESCRIPTION  2008
#define IDS_EVT_COPY            2009
#define IDS_EVT_DENIED          2010
#define IDS_EVT_NO_SERVICE      2011
#define IDS_EVT_CANNOT_READ     2012
#define IDS_EVT_BAD_FILE        2013
#define IDS_EVT_OPEN_FILTER     2014
#define IDS_EVT_SAVE_FILTER     2015
#define IDS_EVT_LIST_FILTER     2016
#define IDS_EVT_CLEAR_ASK       2017
#define IDS_EVT_CLEAR_ERROR     2018
#define IDS_EVT_SAVE_ERROR      2019
#define IDS_EVT_PROPS_ERROR     2020
#define IDS_EVT_EVENT_TITLE     2021
#define IDS_EVT_LOG_TITLE       2022
#define IDS_EVT_SIZE            2023
#define IDS_EVT_SIZE_RANGE      2024
#define IDS_EVT_DAYS_RANGE      2025
#define IDS_EVT_FIRST_EVENT     2026
#define IDS_EVT_LAST_EVENT      2027
#define IDS_EVT_EVENTS_ON       2028
#define IDS_EVT_FIND_TITLE      2029
#define IDS_EVT_FIND_WRAP       2030
#define IDS_EVT_FIND_NOTHING    2031
#define IDS_EVT_KIND_LOG        2032
#define IDS_EVT_KIND_FILE       2033
#define IDS_EVT_DESC_APP        2034
#define IDS_EVT_DESC_SYSTEM     2035
#define IDS_EVT_DESC_SECURITY   2036
#define IDS_EVT_DESC_LINUX      2037
#define IDS_EVT_DESC_CUSTOM     2038
#define IDS_EVT_DESC_FILE       2039
#define IDS_EVT_COPY_VIEW       2040
#define IDS_EVT_TOO_MANY        2041
#define IDS_EVT_ABOUT           2042
#define IDS_EVT_ELEVATE         2043
#define IDS_EVT_FILE_DAMAGED    2044
#define IDS_EVT_DATA_TRUNCATED  2045
#define IDS_EVT_TYPE            2048   /* in the order of enum evt_type */
#define IDS_EVT_COL             2064   /* in the order of enum evt_column */
#define IDS_EVT_COL_TYPE        2080   /* the columns of the list of the logs */
#define IDS_EVT_COL_SIZE        2081

#endif
