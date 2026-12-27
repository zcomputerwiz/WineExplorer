/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#define IDB_POWER_BACKGROUND 1037
#define IDB_POWER_FLAG       1038
#define IDB_TURNOFF_STRIP    1039
#define IDB_LOGOFF_STRIP     1040

#define IDI_START            1020   /* in wexres.dll: our mark */

/* the classic "Log On to Windows" dialog (logon.c, logon.rc) */
#define IDD_LOGON            1500
#define IDC_LOGON_BANNER     1501
#define IDC_LOGON_USER       1502
#define IDC_LOGON_PASSWORD   1503
#define IDC_LOGON_SHUTDOWN   1504
#define IDC_LOGON_OPTIONS    1505
#define IDC_LOGON_LANG       1506

#define IDS_LOGON_TITLE      1510
#define IDS_LOGON_FAILED     1511
#define IDS_LOGON_OPTIONS    1512
#define IDS_LOGON_FEWER      1513
#define IDS_LOGON_PRODUCT    1514
#define IDS_LOGON_COPYRIGHT  1515
#define IDS_LOGON_SESSION    1516
#define IDS_LOGON_LANG_TIP   1517

/* Windows Security and Change Password (security.c, security.rc); the banner is IDC_LOGON_BANNER */
#define IDD_SECURITY         1530
#define IDC_SEC_USER         1531
#define IDC_SEC_SINCE        1532
#define IDC_SEC_LOCK         1533
#define IDC_SEC_LOGOFF       1534
#define IDC_SEC_SHUTDOWN     1535
#define IDC_SEC_PASSWORD     1536
#define IDC_SEC_TASKMGR      1537

#define IDD_CHANGE_PASSWORD  1540
#define IDC_PWD_USER         1541
#define IDC_PWD_OLD          1542
#define IDC_PWD_NEW          1543
#define IDC_PWD_CONFIRM      1544

#define IDS_SEC_USER         1550
#define IDS_SEC_SINCE        1551
#define IDS_PWD_TITLE        1552
#define IDS_PWD_CHANGED      1553
#define IDS_PWD_MISMATCH     1554
#define IDS_PWD_EMPTY        1555
#define IDS_PWD_SHORT        1556
#define IDS_PWD_WRONG        1557
#define IDS_PWD_REFUSED      1558
#define IDS_PWD_REFUSED_WHY  1559
#define IDS_PWD_NO_SERVICE   1560
#define IDS_PWD_UNCERTAIN    1561

/* "End Program" (power_mgmt.c, endprogram.rc) */
#define IDD_END_PROGRAM      1570
