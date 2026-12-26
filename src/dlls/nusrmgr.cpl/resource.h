/*
 * User Accounts (nusrmgr.cpl): resource numbers. scripts/user-accounts-probe.c names some of the controls too.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */

#ifndef __NUSRMGR_RESOURCE_H
#define __NUSRMGR_RESOURCE_H

#define IDI_APPLET              1
#define IDD_FRAME               100

/* the controls of the pages, which nusrmgr.c makes; IDOK is a page's own button, IDCANCEL its Cancel */
#define IDC_BAND                1000
#define IDC_FIRST_LINK          1001
#define IDC_BACK                1001
#define IDC_HOME                1002
#define IDC_TASK_CHANGE         1010
#define IDC_TASK_CREATE         1011
#define IDC_TASK_LOGON          1012
#define IDC_ACC_NAME            1013
#define IDC_ACC_PASSWORD        1014
#define IDC_ACC_NO_PASSWORD     1015
#define IDC_ACC_PICTURE         1016
#define IDC_ACC_TYPE            1017
#define IDC_ACC_DELETE          1018
#define IDC_LAST_LINK           1018
#define IDC_LIST                1030
#define IDC_PICTURE             1031
#define IDC_BROWSE              1032
#define IDC_EDIT_NAME           1040
#define IDC_EDIT_LOGON          1041
#define IDC_EDIT_OLD            1042
#define IDC_EDIT_PASSWORD       1043
#define IDC_EDIT_CONFIRM        1044
#define IDC_TYPE_ADMIN          1050
#define IDC_TYPE_LIMITED        1051
#define IDC_WELCOME             1055
#define IDC_SWITCHING           1056
#define IDC_KEEP_FILES          1057
#define IDC_DELETE_FILES        1058

#define IDS_CPL_NAME            1
#define IDS_CPL_INFO            2

#define IDS_BACK                10
#define IDS_HOME                11
#define IDS_CANCEL              12
#define IDS_ADMIN               13
#define IDS_LIMITED             14
#define IDS_PROTECTED           15
#define IDS_LOGON_NAME_IS       16

#define IDS_PICK_TASK           20
#define IDS_PICK_ACCOUNT        21
#define IDS_OR_PICK             22
#define IDS_TASK_CHANGE         23
#define IDS_TASK_CREATE         24
#define IDS_TASK_LOGON          25
#define IDS_WHAT_CHANGE         26

/* the tasks of an account; the own account's words follow by 10 */
#define IDS_ACC_NAME            30
#define IDS_ACC_CREATE_PASSWORD 31
#define IDS_ACC_PASSWORD        32
#define IDS_ACC_NO_PASSWORD     33
#define IDS_ACC_PICTURE         34
#define IDS_ACC_TYPE            35
#define IDS_ACC_DELETE          36
#define IDS_OWN                 10
#define IDS_BLANK_LIMITED       47

#define IDS_NAME_HEAD           50
#define IDS_NAME_HEAD_OWN       51
#define IDS_NAME_ASK            52
#define IDS_NAME_NOTE           53
#define IDS_NAME_BUTTON         54

#define IDS_PW_HEAD             60
#define IDS_PW_HEAD_CREATE      61
#define IDS_PW_HEAD_OWN         62
#define IDS_PW_HEAD_NEW         63
#define IDS_PW_RESET_WARN       64
#define IDS_PW_ASK              65
#define IDS_PW_ASK_AGAIN        66
#define IDS_PW_NOTE             67
#define IDS_PW_BUTTON           68
#define IDS_PW_BUTTON_CREATE    69
#define IDS_NOPW_HEAD           70
#define IDS_NOPW_HEAD_OWN       71
#define IDS_NOPW_NOTE           72
#define IDS_NOPW_ASK            73
#define IDS_NOPW_BUTTON         74

#define IDS_PIC_HEAD            80
#define IDS_PIC_HEAD_OWN        81
#define IDS_PIC_NOTE            82
#define IDS_PIC_BROWSE          83
#define IDS_PIC_BUTTON          84
#define IDS_PIC_FILTER          85

#define IDS_TYPE_HEAD           90
#define IDS_TYPE_HEAD_OWN       91
#define IDS_TYPE_HEAD_NEW       92
#define IDS_TYPE_ADMIN_TEXT     93
#define IDS_TYPE_LIMITED_TEXT   94
#define IDS_TYPE_ONLY_ADMIN     95
#define IDS_TYPE_BUTTON         96
#define IDS_NEW_BUTTON          97

#define IDS_DEL_HEAD            100
#define IDS_DEL_TEXT            101
#define IDS_DEL_KEEP            102
#define IDS_DEL_FILES           103
#define IDS_DEL_LOGGED_ON       104
#define IDS_DEL_SURE_HEAD       105
#define IDS_DEL_SURE_KEEP       106
#define IDS_DEL_SURE_FILES      107
#define IDS_DEL_BUTTON          108

#define IDS_NEW_HEAD            110
#define IDS_NEW_ASK             111
#define IDS_NEW_NOTE            112
#define IDS_NEW_LOGON           113
#define IDS_NEW_LOGON_NOTE      114
#define IDS_NEXT                115

#define IDS_LOGON_HEAD          120
#define IDS_LOGON_WELCOME       121
#define IDS_LOGON_WELCOME_TEXT  122
#define IDS_LOGON_SWITCHING     123
#define IDS_LOGON_SWITCH_TEXT   124
#define IDS_LOGON_BUTTON        125

#define IDS_MSG_NAME_EMPTY      130
#define IDS_MSG_LOGON_EMPTY     131
#define IDS_MSG_NAME_USED       132
#define IDS_MSG_MISMATCH        133
#define IDS_MSG_PW_EMPTY        134
#define IDS_MSG_OLD_WRONG       135
#define IDS_MSG_OLD_UNCHECKED   136
#define IDS_MSG_NOT_A_PICTURE   137
#define IDS_MSG_FAILED          138
#define IDS_MSG_NO_ACCOUNTS     139
#define IDS_MSG_DEL_PENDING     140
#define IDS_MSG_DATA_CLOSES     141
#define IDS_MSG_NOPW_BUSY       142

#define IDS_ERR_EXISTS          150
#define IDS_ERR_BAD_NAME        151
#define IDS_ERR_PASSWORD_SHORT  152
#define IDS_ERR_NOT_FOUND       153
#define IDS_ERR_LAST_ADMIN      154
#define IDS_ERR_LOGGED_ON       155
#define IDS_ERR_DENIED          156
#define IDS_ERR_UNREACHABLE     157
#define IDS_ERR_BUSY            158
#define IDS_ERR_UNCERTAIN       159

#endif /* __NUSRMGR_RESOURCE_H */
