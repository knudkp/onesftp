/* OneSFTP - resource.h */
#ifndef ONESFTP_RESOURCE_H
#define ONESFTP_RESOURCE_H

#define IDI_APP            1
#define IDR_MENU           2

/* Menu / kommandoer */
#define IDM_CONNECT        1001
#define IDM_DISCONNECT     1002
#define IDM_IMPORT_WINSCP  1003
#define IDM_IMPORT_FZ      1004
#define IDM_EXIT           1005
#define IDM_QUICKCONNECT   1006

#define IDM_VIEW           1010
#define IDM_EDIT           1011
#define IDM_NEWFILE        1012
#define IDM_COPY           1013
#define IDM_MOVE           1014
#define IDM_MKDIR          1015
#define IDM_DELETE         1016
#define IDM_RENAME         1017
#define IDM_PROPS          1018
#define IDM_COPYPATH       1019
#define IDM_COPYAS         1020
#define IDM_OPEN           1021

#define IDM_SEL_GROUP      1030
#define IDM_UNSEL_GROUP    1031
#define IDM_SEL_ALL        1032
#define IDM_SEL_INVERT     1033
#define IDM_SEL_NONE       1034
#define IDM_COMPARE        1035

#define IDM_SYNC           1040
#define IDM_CMD            1041
#define IDM_SWAP           1042
#define IDM_REFRESH        1043
#define IDM_GOTO           1044
#define IDM_HOME           1045
#define IDM_ROOT           1046
#define IDM_PARENT         1047
#define IDM_TARGET_EQ      1048

#define IDM_HIDDEN         1050
#define IDM_SORT_NAME      1051
#define IDM_SORT_EXT       1052
#define IDM_SORT_TIME      1053
#define IDM_SORT_SIZE      1054
#define IDM_LOG            1055
#define IDM_DRIVE_L        1056
#define IDM_DRIVE_R        1057

#define IDM_SETTINGS       1060
#define IDM_THEME_LIGHT    1061
#define IDM_THEME_DARK     1062
#define IDM_THEME_HC       1063
#define IDM_XLOG           1064
#define IDM_LOCK           1065
#define IDM_HELP           1070
#define IDM_UPDATE         1072
#define IDM_EXPORT         1073
#define IDM_IMPORT         1074
#define IDM_TECH           1075
#define IDM_IMPORTAPP      1076
#define IDM_PORTABLE       1077
#define IDM_THEME_USER     1066
#define IDM_THEME_EDIT     1067
#define IDM_LANG_DA        1080   /* rækkefølge = menuens: dansk først, så alfabetisk */
#define IDM_LANG_DE        1081
#define IDM_LANG_EN        1082
#define IDM_LANG_AUTO      1083
#define IDM_SPLIT_EQUAL    1084   /* skillelinjen mellem panelerne */
#define IDM_SPLIT_LEFT     1085
#define IDM_SPLIT_RIGHT    1086
#define IDM_GREENCONN      1087   /* Vis → Grønne Forbind-knapper */
#define IDM_SCRLOCK        1088   /* Session → Skærmlås */
#define IDM_ARCOPEN        1089   /* Filer → Åbn som arkiv (Ctrl+PgDn) */
#define IDM_ARCCLOSE       1090   /* Filer → Luk arkiv */
#define IDM_REDDISC        1091   /* Vis → Farvede knapper → Rød Afbryd */
#define IDM_ARCNEW         1092   /* Filer → Pak i nyt arkiv (Alt+F5) */
#define IDM_LICENSES       1093   /* Hjælp → Licenser */
#define IDM_APPEARANCE     1094   /* Vis → Udseende... */
#define IDM_SEARCH         1007
#define IDM_DIRSIZE        1008   /* Marker → Beregn mappestørrelser (Alt+Shift+Enter) */   /* Kommandoer → Søg efter filer (Alt+F7) */
#define IDD_SEARCH         130
#define IDC_FS_NAME        800
#define IDC_FS_TEXT        801
#define IDC_FS_SUB         802
#define IDC_FS_LIST        803
#define IDC_FS_GO          804
#define IDC_FS_WHERE       805
#define IDC_FS_L1          806
#define IDC_FS_L2          807
#define IDC_FS_COUNT       808
#define IDC_FS_FIND        809
#define IDC_FS_COPY        814   /* Søg efter filer: kopiér de markerede til det andet panel (F5) */
#define IDC_S_ZOOML        810
#define IDC_S_ZOOM         811
#define IDC_S_VOLL         812
#define IDC_S_VOL          813
#define IDC_S_SZL          815      /* filstørrelser: enhed / decimaler / eksempel */
#define IDC_S_SZUNIT       816
#define IDC_S_SZL2         817
#define IDC_S_SZDEC        818
#define IDC_S_SZEX         819
#define IDM_FAVS           1095   /* Kommandoer → Favoritmapper (Ctrl+D) */
#define IDM_TABNEW         1096   /* Kommandoer → Nyt faneblad (Ctrl+T) */
#define IDM_TABCLOSE       1097   /* Kommandoer → Luk faneblad (Ctrl+W) */
#define IDM_QUICKVIEW      1098   /* Vis → Hurtigvisning (Ctrl+Q) */
#define IDM_FAVADD         1099   /* (popup) tilføj aktuel mappe */
#define IDM_FAVEDIT        1130   /* (popup) slet favorit-undermenu-base: 1131..1150 */
#define IDM_FAV_BASE       1160   /* 1160..1179 = favoritter */
#define IDM_FAVDEL_BASE    1180   /* 1180..1199 = slet favorit */
#define IDR_LANG_DE        901
#define IDR_LANG_EN        902
#define IDR_TECH_DE        903
#define IDR_TECH_EN        904
#define IDR_LICENSES       905   /* TREDJEPARTSLICENSER.txt */
#define IDR_HELP_DA        910
#define IDR_HELP_DE        911
#define IDR_HELP_EN        912
#define IDD_COLORS         115
#define IDC_C_BASE         570
#define IDC_C_PRESET       571
#define IDC_C_RESET        572
#define IDC_C_COL0         580    /* 580..594 farvefelter */
#define IDC_C_DEF0         600    /* 600..614 "Standard"-knapper */
#define IDR_TECH           900
#define IDM_ABOUT          1071

#define IDM_DRIVE_BASE     1100   /* 1100..1125 = drev A..Z */

/* Dialoger */
#define IDD_SITES          100
#define IDD_INPUT          101
#define IDD_PROPS          102
#define IDD_SETTINGS       103
#define IDD_TEXT           104
#define IDD_PROGRESS       105
#define IDD_SYNC           107
#define IDD_LOCK           108
#define IDD_EXPORT         109
#define IDD_IMPORT         110
#define IDD_LOG            111
#define IDD_ABOUT          112
#define IDD_SITEXP         113
#define IDD_IMPORTAPP      114

/* Site manager */
#define IDC_SITELIST       200
#define IDC_PROVIDER       201
#define IDC_DOMAIN         202
#define IDC_FILL           203
#define IDC_NAME           204
#define IDC_PROTO          205
#define IDC_HOST           206
#define IDC_PORT           207
#define IDC_USER           208
#define IDC_PASS           209
#define IDC_SAVEPASS       210
#define IDC_KEYFILE        211
#define IDC_BROWSEKEY      212
#define IDC_AGENT          213
#define IDC_RDIR           214
#define IDC_LDIR           215
#define IDC_BROWSELDIR     216
#define IDC_NOTES          217
#define IDC_SAVE           221
#define IDC_NEW            222
#define IDC_DELSITE        223
#define IDC_CLONE          224
#define IDC_IMPORT         225
#define IDC_SHOWPASS       226
#define IDC_PROVNOTE       227

/* Input */
#define IDC_PROMPT         230
#define IDC_INPUT          231

/* Egenskaber */
#define IDC_P_NAME         240
#define IDC_P_INFO         241
#define IDC_P_UR           242
#define IDC_P_UW           243
#define IDC_P_UX           244
#define IDC_P_GR           245
#define IDC_P_GW           246
#define IDC_P_GX           247
#define IDC_P_OR           248
#define IDC_P_OW           249
#define IDC_P_OX           250
#define IDC_P_OCTAL        251
#define IDC_P_RECURSE      252

/* Indstillinger */
#define IDC_S_EDITOR       260
#define IDC_S_BROWSE       261
#define IDC_S_CONFDEL      262
#define IDC_S_CONFOW       263
#define IDC_S_HIDDEN       264
#define IDC_S_KEEPTIME     265
#define IDC_S_RECYCLE      266

/* Sikkerhed (indstillinger) */
#define IDC_S_STRONG       300
#define IDC_S_TLS13        301
#define IDC_S_STRICT       302
#define IDC_S_WARNPLAIN    303
#define IDC_S_PASV         304
#define IDC_S_MOTW         305
#define IDC_S_XLOG         306
#define IDC_S_OPENLOG      307
#define IDC_S_IDLE         308
#define IDC_S_PERMMODE     309
#define IDC_S_FPERM        310
#define IDC_S_DPERM        311
#define IDC_S_MASTERST     312
#define IDC_S_MASTERSET    313
#define IDC_S_MASTERDEL    314
#define IDC_S_PGGEN        315
#define IDC_S_PGSEC        316
#define IDC_S_REMPOS       317
#define IDC_S_LMODE        318
#define IDC_S_LDIR         319
#define IDC_S_LBROWSE      320
#define IDC_S_RMODE        321
#define IDC_S_RDIR         322
#define IDC_S_RBROWSE      323
#define IDC_S_VLEVEL       324
#define IDC_S_CAPTURE      325
#define IDC_S_UPDATE       327
#define IDC_S_PGCON        360
#define IDC_S_LOCKWIN      361
#define IDC_S_NOSAVE       362
#define IDC_S_FL1          363
#define IDC_S_CONNPANEL    364
#define IDC_S_FL2          365
#define IDC_S_TIMEOUT      366
#define IDC_S_FL3          367
#define IDC_S_FL4          368
#define IDC_S_KEEPALIVE    369
#define IDC_S_FL5          370
#define IDC_S_FL6          371
#define IDC_S_LIMUP        372
#define IDC_S_FL7          373
#define IDC_S_FL8          374
#define IDC_S_LIMDN        375
#define IDC_S_FL9          376
#define IDC_S_PANE         377
#define IDC_S_EXPORT       378
#define IDC_S_IMPORT       379
#define IDC_S_LOGDISK      380
#define IDC_S_MSDLL        381
#define IDC_S_EXTRAHARD    382
#define IDC_S_TREE         383
#define IDC_S_DLHEAD       384
#define IDC_S_DL1          385
#define IDC_S_DL2          386
#define IDC_S_DL3          387
#define IDC_S_DONATE       388
#define IDC_S_HELP0        400
/* Indstillinger 1.7.3 (sider, oversigter, system, enterprise) */
#define IDC_S_PTITLE        700
#define IDC_S_PDESC         701
#define IDC_S_OVTEXT        702
#define IDC_S_SECSCORE      703
#define IDC_S_SECLIST       704
#define IDC_S_SECREC        705
#define IDC_S_THEME         706
#define IDC_S_VL1           707
#define IDC_S_VL2           708
#define IDC_S_LANG          709
#define IDC_S_LL1           710
#define IDC_S_DATEFMT       711
#define IDC_S_LL2           712
#define IDC_S_LL3           713
#define IDC_S_TLSVER        714
#define IDC_S_TLSL          715
#define IDC_S_REVOKE        716
#define IDC_S_BLOCKPLAIN    717
#define IDC_S_EXEDL         718
#define IDC_S_EXEL          719
#define IDC_S_CLEARHIST     720
#define IDC_S_EVLOG         721
#define IDC_S_EVREG         722
#define IDC_S_EVNOTE        723
#define IDC_S_DDL1          724
#define IDC_S_DDPATH        725
#define IDC_S_DDOPEN        726
#define IDC_S_DDL2          727
#define IDC_S_DDMODE        728
#define IDC_S_DDDIR         729
#define IDC_S_DDBROWSE      730
#define IDC_S_DDMOVE        731
#define IDC_S_DDNOTE        732
#define IDC_S_BKAUTO        733
#define IDC_S_BKLIST        734
#define IDC_S_BKNOW         735
#define IDC_S_BKREST        736
#define IDC_S_BKOPEN        737
#define IDC_S_BKNOTE        738
#define IDC_S_UPNOW         739
#define IDC_S_UPVER         740
#define IDC_S_ORGSTAT       741
#define IDC_S_DEFL          742
#define IDC_S_DEFFILE       743
#define IDC_S_DEFBROWSE     744
#define IDC_S_DEFNOTE       745
#define IDC_S_DEFMAKE       746
#define IDC_S_ORDLIST       747
#define IDC_S_ORDTEXT       748
/* Skærmlås 1.8 */
#define IDC_S_LOCKWINMODE   749
#define IDC_S_LOCKAUTH      750
#define IDC_S_LOCKCODE      751
#define IDC_S_SCRLOCK       752
#define IDC_S_SL7           753
#define IDC_S_SL8           754
#define IDC_S_SL9           755
#define IDC_S_SL10          756

/* eksport/import */
#define IDC_X_SET          500
#define IDC_X_SITES        501
#define IDC_X_HOSTS        502
#define IDC_X_PASS         503
#define IDC_X_INFO         504
#define IDC_X_PW1          505
#define IDC_X_PW2          506
#define IDC_X_L1           507
#define IDC_X_L2           508
#define IDC_X_L3           509
#define IDC_X_WARN         510

#define IDC_S_CLIP         326
#define IDC_S_GL1          330
#define IDC_S_GL2          331
#define IDC_S_GL3          332
#define IDC_S_SL1          333
#define IDC_S_SL2          334
#define IDC_S_SL3          335
#define IDC_S_SL4          336
#define IDC_S_SL5          337
#define IDC_S_SL6          338
#define IDC_S_GBOX         339
#define IDC_S_SBOX         340

/* Låseskærm */
#define IDC_L_TEXT         350
#define IDC_L_PASS         351
#define IDC_L_WAIT         352
#define IDC_L_RESET        353

/* Site manager: region */
#define IDC_REGION         228
#define IDC_REGIONLBL      229
#define IDC_LBL_HOST       232
#define IDC_LBL_USER       233
#define IDC_LBL_PASS       234
#define IDC_LBL_RDIR       235
#define IDC_LBL_KEY        236

/* Tekstvindue (log, hjælp, kommando) */
#define IDC_T_EDIT         270
#define IDC_T_COPY         271
#define IDC_T_CLEAR        272

/* Fremdrift */
#define IDC_G_OP           280
#define IDC_G_FILE         281
#define IDC_G_BAR1         282
#define IDC_G_BAR2         283
#define IDC_G_STAT         284
#define IDC_G_ASKH         285      /* spørgsmål i fremskridtsvinduet: overskrift */
#define IDC_G_ASKT         286      /*   tekst */
#define IDC_G_B0           293      /*   knapper 293-299 */

/* Synkronisering */
#define IDC_Y_TEXT         290
#define IDC_Y_DELETE       291
#define IDC_Y_SIZEONLY     292


/* logvindue */
#define IDC_L_L1           520
#define IDC_L_FILTER       521
#define IDC_L_L2           522
#define IDC_L_SEARCH       523
#define IDC_L_FOLLOW       524
#define IDC_L_LIST         525
#define IDC_L_STATUS       526
#define IDC_L_COPY         527
#define IDC_L_TXT          528
#define IDC_L_CSV          529
#define IDC_L_CLEAR        530

/* Om */
#define IDC_A_BANNER       540
#define IDC_A_PROTO        541
#define IDC_A_L1           542
#define IDC_A_SEC          543
#define IDC_A_L2           544
#define IDC_A_EXE          545
#define IDC_A_L3           546
#define IDC_A_SHA          547
#define IDC_A_L4           548
#define IDC_A_DATA         549
#define IDC_A_L5           550
#define IDC_A_UPD          551
#define IDC_A_COPYR        552
#define IDC_A_WEB          553
#define IDC_A_DONATE       554
#define IDC_A_CHECK        555
#define IDC_A_TECH         556
#define IDC_A_COPY         557

/* import fra andre programmer, eksport af én forbindelse */
#define IDC_IA_PROGS       560
#define IDC_IA_FILE        561
#define IDC_IA_INFO        562
#define IDC_IA_LIST        563
#define IDC_IA_PASS        564
#define IDC_IA_STAT        565
#define IDC_IA_ALL         566
#define IDC_SITEEXP        567
#define IDC_SITEDISC       757   /* Site Manager: Afbryd forbindelse */
/* Indstillinger → Udseende, Lyd og Ekstra funktioner */
#define IDC_S_THEMEEDIT    760
#define IDC_S_ACCL         761
#define IDC_S_ACCENT       762
#define IDC_S_ACCPICK      763
#define IDC_S_ACCSW        764
#define IDC_S_BTNL         765
#define IDC_S_GREENBTN     766
#define IDC_S_REDBTN       767
#define IDC_S_TYPECOL      768
#define IDC_S_TYPEL1       769
#define IDC_S_TYPEGRP      770
#define IDC_S_TYPEPICK     771
#define IDC_S_TYPESW       772
#define IDC_S_TYPEL2       773
#define IDC_S_TYPEEXT      774
#define IDC_S_TYPEDEF      775
#define IDC_S_SND0         776   /* 776..780 */
#define IDC_S_SNDP0        781   /* 781..785 */
#define IDC_S_SNDNOTE      786
#define IDC_S_SNDWIN       787
#define IDC_S_FNOTIFY      788
#define IDC_S_FTABS        789
#define IDC_S_FFAV         790
#define IDC_S_FQV          791
#define IDC_S_FN1          792   /* 792..796 */
#define IDC_S_SND1         777
#define IDC_S_SNDP1        782
#define IDC_S_SND2         778
#define IDC_S_SNDP2        783
#define IDC_S_SND3         779
#define IDC_S_SNDP3        784
#define IDC_S_SND4         780
#define IDC_S_SNDP4        785
#define IDC_S_FN2          793
#define IDC_S_FN3          794
#define IDC_S_FN4          795
#define IDC_S_FN5          796

/* 1.9.0: ikonlinjen */
#define IDM_TOOLBAR        1200   /* Vis → Ikonlinje (til/fra) */
#define IDM_TBSETTINGS     1201   /* Indstillinger → Ikonlinje */
#define IDM_TBADDSITE      1202   /* Site Manager: Føj til ikonlinje */
#define IDC_TOOLBAR        1600   /* selve linjen */
#define IDC_S_TBON         1601
#define IDC_S_TBSIZEL      1602
#define IDC_S_TBSIZE       1603
#define IDC_S_TBTEXT       1604
#define IDC_S_TBCOLL       1616   /* Ikonlinje: "Farver:" */
#define IDC_S_TBCOLOR      1617   /* Ikonlinje: farve eller sort/hvid */
#define IDC_S_WELCOME      1618   /* Velkommen-siden */
#define IDC_S_WBANNER      1619   /* Velkommen: animeret logo */
#define IDC_S_WHEAD        1620   /* Velkommen: overskrift */
#define IDC_S_TBLISTL      1605
#define IDC_S_TBLIST       1606
#define IDC_S_TBUP         1607
#define IDC_S_TBDOWN       1608
#define IDC_S_TBREN        1609
#define IDC_S_TBDEL        1610
#define IDC_S_TBADD        1611
#define IDC_S_TBRESET      1612
#define IDC_S_TBLOCK       1613
#define IDC_S_TBBLOCK      1614
#define IDC_S_TBNOTE       1615

#endif
