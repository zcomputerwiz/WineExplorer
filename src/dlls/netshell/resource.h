/*
 * Network Connections Shell Extension Resource Definitions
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

#ifndef __NETSHELL_RESOURCE_H
#define __NETSHELL_RESOURCE_H

#define IDI_NETSHELL    100
#define IDI_NCW         101

#define IDS_NETCON_NAME 1001
#define IDS_NETCON_INFO 1002

/* Network Connections: the dialogs' own ids, above those of the shell below */
#define IDD_NET_DETAILS          120
#define IDD_REPAIR               121
#define IDD_TCP_GENERAL          122
#define IDD_TCP_ADV_IP           123
#define IDD_TCP_ADV_DNS          124
#define IDD_TCP_ADV_WINS         125
#define IDD_TCP_ADV_OPTIONS      126
#define IDD_TCP6_GENERAL         127
#define IDD_ASK_ADDRESS          128
#define IDD_ASK_GATEWAY          129
#define IDD_ASK_SERVER           130
#define IDD_ASK_SUFFIX           131

#define IDC_BTN_SM_WIRELESS      1443
#define IDC_NETPROP_LBL_USING    1620
#define IDC_NETPROP_LBL_ITEMS    1621

#define IDC_DETAILS_LIST         1701
#define IDC_REPAIR_ICON          1702
#define IDC_REPAIR_STEP1         1703
#define IDC_REPAIR_RESULT1       1704
#define IDC_REPAIR_STEP2         1705
#define IDC_REPAIR_RESULT2       1706
#define IDC_REPAIR_TEXT          1707

#define IDC_TCP_AUTO             1711
#define IDC_TCP_MANUAL           1712
#define IDC_TCP_ADDRESS          1713
#define IDC_TCP_MASK             1714
#define IDC_TCP_GATEWAY          1715
#define IDC_TCP_DNS_AUTO         1716
#define IDC_TCP_DNS_MANUAL       1717
#define IDC_TCP_DNS1             1718
#define IDC_TCP_DNS2             1719
#define IDC_TCP_ADVANCED         1720
#define IDC_TCP_LBL_ADDRESS      1721
#define IDC_TCP_LBL_MASK         1722
#define IDC_TCP_LBL_GATEWAY      1723
#define IDC_TCP_LBL_DNS1         1724
#define IDC_TCP_LBL_DNS2         1725

#define IDC_ADV_ADDRESSES        1731
#define IDC_ADV_ADDRESS_ADD      1732
#define IDC_ADV_ADDRESS_EDIT     1733
#define IDC_ADV_ADDRESS_REMOVE   1734
#define IDC_ADV_GATEWAYS         1735
#define IDC_ADV_GATEWAY_ADD      1736
#define IDC_ADV_GATEWAY_EDIT     1737
#define IDC_ADV_GATEWAY_REMOVE   1738
#define IDC_ADV_AUTOMETRIC       1739
#define IDC_ADV_DNS              1741
#define IDC_ADV_DNS_ADD          1742
#define IDC_ADV_DNS_EDIT         1743
#define IDC_ADV_DNS_REMOVE       1744
#define IDC_ADV_DNS_UP           1745
#define IDC_ADV_DNS_DOWN         1746
#define IDC_ADV_SUFFIX_PRIMARY   1747
#define IDC_ADV_SUFFIX_THESE     1748
#define IDC_ADV_SUFFIXES         1751
#define IDC_ADV_SUFFIX_ADD       1752
#define IDC_ADV_SUFFIX_EDIT      1753
#define IDC_ADV_SUFFIX_REMOVE    1754
#define IDC_ADV_SUFFIX_UP        1755
#define IDC_ADV_SUFFIX_DOWN      1756

#define IDC_ASK_ADDRESS          1761
#define IDC_ASK_MASK             1762
#define IDC_ASK_AUTOMETRIC       1763
#define IDC_ASK_METRIC           1764
#define IDC_ASK_LBL_METRIC       1765
#define IDC_ASK_TEXT             1766


/* Network dialog ids retained from the shell. */
/*
 * Explorer resource definitions
 *
 * Copyright 2011 Jay Yang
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

#ifndef __WINE_EXPLORER_RESOURCE_H
#define __WINE_EXPLORER_RESOURCE_H

#define IDS_EXPLORER_TITLE 1
#define IDS_PATHBOX_LABEL 2
#define IDS_START_LABEL 3
#define IDS_RUN 4
#define IDS_EXIT_LABEL 5
#define IDS_EXIT_PROMPT 6
#define IDS_DESKTOP_TITLE 7

/* Dialogs */
#define IDD_TASKBARPROP       101
#define IDD_STARTMENUPROP     102

/* Taskbar Property Controls */
#define IDC_LOCKTASKBAR       1101
#define IDC_AUTOHIDETASKBAR   1102
#define IDC_ONTOPTASKBAR      1103
#define IDC_GROUPTASKBAR      1104
#define IDC_QUICKLAUNCH       1105
#define IDC_SHOWCLOCK         1106
#define IDC_HIDEINACTIVEICONS 1107
#define IDC_TASKBAR_PREVIEW   1108

/* Start Menu Property Controls */
#define IDC_START_CLASSIC     1201
#define IDC_START_TWOCOLUMN   1202
#define IDC_START_MODERN      1203
#define IDC_START_CUSTOMIZE   1204
#define IDC_START_PREVIEW     1205

/* Context Menus */
#define IDM_TASKBAR_CASCADE      2001
#define IDM_TASKBAR_TILE_H       2002
#define IDM_TASKBAR_TILE_V       2003
#define IDM_TASKBAR_SHOWDESKTOP  2004
#define IDM_TASKBAR_TASKMGR      2005
#define IDM_TASKBAR_LOCK         2006
#define IDM_TASKBAR_PROPERTIES   2007
#define IDM_TASKBAR_SETTIME      2008
#define IDM_TASKBAR_NOTIFYCUST   2009
#define IDM_TASKBAR_UNDO         2010

#define IDM_STARTBTN_OPEN        2011
#define IDM_STARTBTN_EXPLORE     2012
#define IDM_STARTBTN_SEARCH      2013
#define IDM_STARTBTN_PROPERTIES  2014
#define IDM_STARTBTN_OPEN_ALL    2020
#define IDM_STARTBTN_EXPLORE_ALL 2021

#define IDM_ITEM_OPEN            2021
#define IDM_ITEM_EXPLORE         2022
#define IDM_ITEM_MANAGE          2023
#define IDM_ITEM_EMPTY_RECYCLE   2024
#define IDM_ITEM_DELETE          2025
#define IDM_ITEM_PROPERTIES      2026

/* Network Tray and Wireless Icons */
#define IDI_NET_BLANK            1001
#define IDI_NET_DISCONNECT       1002
#define IDI_NET_PLUGGED          1003
#define IDI_NET_RECV             1004
#define IDI_NET_XMIT             1005
#define IDI_NET_XMITRECV         1006
#define IDI_NET_SIG0             1007
#define IDI_NET_SIG1             1008
#define IDI_NET_SIG2             1009
#define IDI_NET_SIG3             1010
#define IDI_NET_SIG4             1011
#define IDI_NET_SIG5             1012
#define IDI_NET_WIRELESS         1013
#define IDB_WZC_LISTICONS        1014

/* Dialogs */
#define IDD_WZCQCFG              103
#define IDD_STATMON_GENERAL_LAN  104
#define IDD_STATMON_GENERAL_WLAN 107

/* Wireless Quick Config Controls */
#define IDC_WZCQCFG_LBL_INFO     1301
#define IDC_WZCQCFG_LBL_NETWORKS 1302
#define IDC_WZCQCFG_NETWORKS     1303
#define IDC_WZCQCFG_ICO_WARN     1304
#define IDC_WZCQCFG_LBL_NOWKINFO 1305
#define IDC_WZCQCFG_CHK_NOWK     1306
#define IDC_WZCQCFG_LBL_WKINFO   1307
#define IDC_WZCQCFG_LBL_WEPK     1308
#define IDC_WZCQCFG_WEPK         1309
#define IDC_WZCQCFG_LBL_WEPK2    1310
#define IDC_WZCQCFG_WEPK2        1311
#define IDC_WZCQCFG_CHK_SHOWPWD  1312
#define IDC_WZCQCFG_REFRESH      1313
#define IDC_WZCQCFG_ADVANCED     1314
#define IDC_WZCQCFG_CONNECT      1315

/* Status Monitor Controls */
#define IDC_STATMON_TAB          1401
#define IDC_TXT_SM_STATUS        1402
#define IDC_TXT_SM_DURATION      1403
#define IDC_TXT_SM_SPEED         1404
#define IDC_TXT_SM_SSID          1405
#define IDC_CTL_SM_SIGNAL        1406
#define IDC_TXT_SM_BYTES_TRANS   1407
#define IDC_TXT_SM_BYTES_RCVD    1408
#define IDC_TXT_SM_PKTS_TRANS    1409
#define IDC_TXT_SM_PKTS_RCVD     1410
#define IDC_TXT_SM_IP            1411
#define IDC_TXT_SM_SUBNET        1412
#define IDC_TXT_SM_GATEWAY       1413
#define IDC_TXT_SM_DHCP          1414
#define IDC_BTN_SM_PROPERTIES    1415
#define IDC_BTN_SM_DISABLE       1416
#define IDC_BTN_SM_REPAIR        1417
#define IDC_ICO_SM_ACTIVITY      1418
#define IDC_LBL_SM_STATUS        1421
#define IDC_LBL_SM_DUR           1422
#define IDC_LBL_SM_SPEED         1423
#define IDC_LBL_SM_SSID          1424
#define IDC_LBL_SM_SIGNAL        1425
#define IDC_LBL_SM_BYTES         1426
#define IDC_LBL_SM_PKTS          1427
#define IDC_LBL_SM_SENT          1428
#define IDC_LBL_SM_RCVD          1429
#define IDC_LBL_SM_DIVIDER       1430
#define IDC_LBL_SM_TYPE          1431
#define IDC_LBL_SM_IP            1432
#define IDC_LBL_SM_SUBNET        1433
#define IDC_LBL_SM_GW            1434
#define IDC_GRP_SM_CONN          1435
#define IDC_GRP_SM_ACT           1436
#define IDC_GRP_SM_SUPPORT       1437
#define IDC_ICO_SM_SUPPORT       1438
#define IDC_BTN_SM_DETAILS       1439
#define IDC_TXT_SM_SUPPORT_NOTE  1440
#define IDC_LBL_SM_DASH1         1441
#define IDC_LBL_SM_DASH2         1442

/* Volume & Power System Tray Icons */
#define IDI_VOLUME               1015
#define IDI_MUTE                 1016
#define IDI_BATTERYPLUG          1017
#define IDI_BATT                 1018
#define IDI_HOTPLUG              1019
#define IDI_START                1020
#define IDB_STARTBTN             1029
#define IDB_STARTFLAG            1030
#define IDB_BROWSER_TB           1031
#define IDB_BROWSER_TB_HOT       1032
#define IDB_BROWSER_BRAND        1033
#define IDB_BROWSER_GO           1034
#define IDB_BROWSER_GO_HOT       1035
#define IDB_SEARCH_ROVER         1036
#define IDB_POWER_BACKGROUND     1037   /* Turn off computer / Log Off Windows (ReactOS art) */
#define IDB_POWER_FLAG           1038
#define IDB_TURNOFF_STRIP        1039
#define IDB_LOGOFF_STRIP         1040

/* Tray Volume Dialog */
#define IDD_TRAYMASTER           105
#define IDC_TRAY_VOLUME_SLIDER   1501
#define IDC_TRAY_VOLUME_MUTE     1502
#define IDC_TRAY_VOLUME_LABEL    1503

/* Volume Tray Context Menu */
#define IDM_VOL_OPEN_MIXER       2201
#define IDM_VOL_AUDIO_PROPS      2202

/* Power Tray Context Menu */
#define IDM_PWR_OPEN_METER       2301
#define IDM_PWR_PROPERTIES       2302
#define IDM_PWR_SCHEME_BASE      2310

/* Local Area Connection Icons */
#define IDI_NET_LAN              1021
#define IDI_NET_ADAPTER          1022
#define IDI_NET_CLIENT           1023
#define IDI_NET_SERVICE          1024
#define IDI_NET_PROTOCOL         1025

/* Local Area Connection Properties Dialog */
#define IDD_LAN_PROPERTIES       106
#define IDC_NETPROP_TAB          1601
#define IDC_NETPROP_ADAPTER_ICO  1602
#define IDC_NETPROP_ADAPTER_NAME 1603
#define IDC_NETPROP_CONFIGURE    1604
#define IDC_NETPROP_COMPLIST     1605
#define IDC_NETPROP_INSTALL      1606
#define IDC_NETPROP_UNINSTALL    1607
#define IDC_NETPROP_PROPERTIES   1608
#define IDC_NETPROP_DESCGROUP    1609
#define IDC_NETPROP_DESC         1610
#define IDC_NETPROP_SHOWICON     1611
#define IDC_NETPROP_NOTIFY       1612
#define IDC_NETPROP_FW_GROUP     1613
#define IDC_NETPROP_FIREWALL     1614
#define IDC_NETPROP_FW_LINK      1615
#define IDC_NETPROP_ICS_GROUP    1616
#define IDC_NETPROP_ICS_SHARE    1617
#define IDC_NETPROP_ICS_BEACON   1618
#define IDC_NETPROP_SETTINGS     1619

/* polkit / UAC-style authentication dialog */
#define IDD_UAC                  2400
#define IDC_UAC_BANNER           2401
#define IDC_UAC_PROGRAM          2402
#define IDC_UAC_PROMPT           2403
#define IDC_UAC_ACCOUNT          2404
#define IDC_UAC_PASSWORD         2405
#define IDC_UAC_USERTILE         2406
#define IDC_UAC_PW_LABEL         2407
#define IDC_UAC_ERROR            2408

/* Taskbar and Start Menu Properties, Customize ... dialogs (ids of the Windows shell where they exist) */
#define IDC_CUSTOMIZE            1007
#define IDC_NOTIFY_ITEMS         1005
#define IDC_COMBO_ACTION         1006
#define IDC_NEWSCHOOL            1132
#define IDC_OLDSCHOOL            1133
#define IDC_STARTMENUPREVIEW     1134
#define IDC_NEWSCHOOLDESCRIPTION 1135
#define IDC_NEWSTARTCUSTOMIZE    1131
#define IDC_OLDSTARTCUSTOMIZE    1130
#define IDC_STARTMENUSETTINGS    1123
#define IDC_RESORT               1124
#define IDC_KILLDOCUMENTS        1125
#define IDC_ADDSHORTCUT          1126
#define IDC_DELSHORTCUT          1127
#define IDC_EXPLOREMENUS         1128
#define IDC_SPCUST_LARGE         1302
#define IDC_SPCUST_SMALL         1303
#define IDC_SPCUST_MINPROGS      1304
#define IDC_SPCUST_MINPROGS_ARROW 1305
#define IDC_SPCUST_HOVEROPEN     1306
#define IDC_SPCUST_RECENT        1308
#define IDB_SPCUST_CLEARDOCS     1309
#define IDB_SPCUST_CLEARPROG     1310
#define IDC_SPCUST_INTERNET      1320
#define IDC_SPCUST_INTERNETCB    1321
#define IDC_SPCUST_EMAIL         1322
#define IDC_SPCUST_EMAILCB       1323
#define IDC_SPCUST_NOTIFYNEW     1326
#define IDB_NOTIFY_RESTOREDEFAULTS 1402
#define IDC_NOTIFY_PREVIEW      1109
#define IDD_START_STYLE          110
#define IDD_START_GENERAL        111
#define IDD_START_ADVANCED       112
#define IDD_CLASSIC_CUSTOMIZE    113
#define IDD_NOTIFY_CUSTOMIZE     114
#define IDS_START_ADVANCED_TIP   115

#endif

#endif /* __NETSHELL_RESOURCE_H */
