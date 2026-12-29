/*
 * pdu_min.h - minimale Definitionen der D-PDU API nach ISO 22900-2 (nur was der Shim braucht).
 * Eigene Fassung; Werte entsprechen dem Standard. Alle Funktionen __stdcall.
 */
#ifndef PDU_MIN_H
#define PDU_MIN_H
#include <windows.h>

typedef unsigned char  UNUM8;
typedef unsigned long  UNUM32;
typedef signed long    SNUM32;
typedef char           CHAR8;

#define PDU_ID_UNDEF        0xFFFFFFFEu
#define PDU_HANDLE_UNDEF    0xFFFFFFFFu

/* Item-Typen */
#define PDU_IT_IO_UNUM32             0x1000
#define PDU_IT_PARAM                 0x1200
#define PDU_IT_RESULT                0x1300
#define PDU_IT_STATUS                0x1301
#define PDU_IT_ERROR                 0x1302
#define PDU_IT_INFO                  0x1303
#define PDU_IT_RSC_ID                0x1400
#define PDU_IT_MODULE_ID             0x1600
#define PDU_IT_UNIQUE_RESP_ID_TABLE  0x1700

/* ComPrimitive-Typen */
#define PDU_COPT_UPDATEPARAM  0x8003
#define PDU_COPT_SENDRECV     0x8004

/* Objekt-Typen */
#define PDU_OBJT_PROTOCOL  0x8021
#define PDU_OBJT_BUSTYPE   0x8022
#define PDU_OBJT_IO_CTRL   0x8023
#define PDU_OBJT_COMPARAM  0x8024
#define PDU_OBJT_PINTYPE   0x8025

/* Status */
#define PDU_COPST_FINISHED   0x8012
#define PDU_COPST_CANCELLED  0x8013
#define PDU_MODST_READY      0x8060

/* Ereignisse */
#define PDU_EVT_DATA_AVAILABLE  0x0801

/* Fehler */
#define PDU_STATUS_NOERROR          0x00
#define PDU_ERR_EVENT_QUEUE_EMPTY   0x71

/* ComParam-Klassen und -Typen */
#define PDU_PC_UNIQUE_ID  6
#define PDU_PT_UNUM32     0x00000105

typedef struct { UNUM32 ItemType; } PDU_ITEM;
typedef struct { UNUM32 ItemType; void *pData; } PDU_DATA_ITEM;

typedef struct {
    UNUM32 ItemType;
    UNUM32 ComParamId;
    UNUM32 ComParamDataType;
    UNUM32 ComParamClass;
    void  *pComParamData;
} PDU_PARAM_ITEM;

typedef struct {
    UNUM32 ModuleTypeId;
    UNUM32 hMod;
    CHAR8 *pVendorModuleName;
    CHAR8 *pVendorAdditionalInfo;
    UNUM32 ModuleStatus;
} PDU_MODULE_DATA;
typedef struct { UNUM32 ItemType; UNUM32 NumEntries; PDU_MODULE_DATA *pModuleData; } PDU_MODULE_ITEM;

typedef struct { UNUM32 hMod; UNUM32 NumIds; UNUM32 *pResourceIdArray; } PDU_RSC_ID_ITEM_DATA;
typedef struct { UNUM32 ItemType; UNUM32 NumModules; PDU_RSC_ID_ITEM_DATA *pResourceIdDataArray; } PDU_RSC_ID_ITEM;
typedef struct { UNUM32 DLCPinNumber; UNUM32 DLCPinTypeId; } PDU_PIN_DATA;
typedef struct { UNUM32 BusTypeId; UNUM32 ProtocolId; UNUM32 NumPinData; PDU_PIN_DATA *pDLCPinData; } PDU_RSC_DATA;

typedef struct { UNUM32 UniqueRespIdentifier; UNUM32 NumParamItems; PDU_PARAM_ITEM *pParams; } PDU_ECU_UNIQUE_RESP_DATA;
typedef struct { UNUM32 ItemType; UNUM32 NumEntries; PDU_ECU_UNIQUE_RESP_DATA *pUniqueData; } PDU_UNIQUE_RESP_ID_TABLE_ITEM;

typedef struct { UNUM32 NumFlagBytes; UNUM8 *pFlagData; } PDU_FLAG_DATA;

typedef struct {
    UNUM32 ItemType;
    UNUM32 hCop;
    void  *pCoPTag;
    UNUM32 Timestamp;
    void  *pData;
} PDU_EVENT_ITEM;

typedef struct { UNUM32 ErrorCodeId; UNUM32 ExtraErrorInfoId; } PDU_ERROR_DATA;

typedef struct {
    PDU_FLAG_DATA RxFlag;
    UNUM32 UniqueRespIdentifier;
    UNUM32 AcceptanceId;
    PDU_FLAG_DATA TimestampFlags;
    UNUM32 TxMsgDoneTimestamp;
    UNUM32 StartMsgTimestamp;
    void  *pExtraInfo;
    UNUM32 NumDataBytes;
    UNUM8 *pDataBytes;
} PDU_RESULT_DATA;

typedef struct {
    UNUM32 MVCI_Part1StandardVersion, MVCI_Part2StandardVersion, HwSerialNumber;
    CHAR8  HwName[64];
    UNUM32 HwVersion, HwDate, HwInterface;
    CHAR8  FwName[64];
    UNUM32 FwVersion, FwDate;
    CHAR8  VendorName[64];
    CHAR8  PDUApiSwName[64];
    UNUM32 PDUApiSwVersion, PDUApiSwDate;
} PDU_VERSION_DATA;

typedef struct {
    UNUM32 ResponseType;
    UNUM32 AcceptanceId;
    UNUM32 NumMaskPatternBytes;
    UNUM8 *pMaskData;
    UNUM8 *pPatternData;
    UNUM32 NumUniqueRespIds;
    UNUM32 *pUniqueRespIds;
} PDU_EXP_RESP_DATA;

typedef struct {
    UNUM32 Time;
    SNUM32 NumSendCycles;
    SNUM32 NumReceiveCycles;
    UNUM32 TempParamUpdate;
    PDU_FLAG_DATA TxFlag;
    UNUM32 NumPossibleExpectedResponses;
    PDU_EXP_RESP_DATA *pExpectedResponseArray;
} PDU_COP_CTRL_DATA;

typedef void (__stdcall *PDU_CALLBACK)(UNUM32 evt, UNUM32 hMod, UNUM32 hCLL, void *pCllTag, void *pApiTag);

typedef UNUM32 (__stdcall *T_PDUConstruct)(CHAR8 *, void *);
typedef UNUM32 (__stdcall *T_PDUDestruct)(void);
typedef UNUM32 (__stdcall *T_PDUGetModuleIds)(PDU_MODULE_ITEM **);
typedef UNUM32 (__stdcall *T_PDUModuleConnect)(UNUM32);
typedef UNUM32 (__stdcall *T_PDUModuleDisconnect)(UNUM32);
typedef UNUM32 (__stdcall *T_PDUGetObjectId)(UNUM32, CHAR8 *, UNUM32 *);
typedef UNUM32 (__stdcall *T_PDUGetResourceIds)(UNUM32, PDU_RSC_DATA *, PDU_RSC_ID_ITEM **);
typedef UNUM32 (__stdcall *T_PDUCreateComLogicalLink)(UNUM32, PDU_RSC_DATA *, UNUM32, void *, UNUM32 *, PDU_FLAG_DATA *);
typedef UNUM32 (__stdcall *T_PDUDestroyComLogicalLink)(UNUM32, UNUM32);
typedef UNUM32 (__stdcall *T_PDUConnect)(UNUM32, UNUM32);
typedef UNUM32 (__stdcall *T_PDUDisconnect)(UNUM32, UNUM32);
typedef UNUM32 (__stdcall *T_PDUGetComParam)(UNUM32, UNUM32, UNUM32, PDU_PARAM_ITEM **);
typedef UNUM32 (__stdcall *T_PDUSetComParam)(UNUM32, UNUM32, PDU_PARAM_ITEM *);
typedef UNUM32 (__stdcall *T_PDUSetUniqueRespIdTable)(UNUM32, UNUM32, PDU_UNIQUE_RESP_ID_TABLE_ITEM *);
typedef UNUM32 (__stdcall *T_PDUStartComPrimitive)(UNUM32, UNUM32, UNUM32, UNUM32, UNUM8 *, PDU_COP_CTRL_DATA *, void *, UNUM32 *);
typedef UNUM32 (__stdcall *T_PDUCancelComPrimitive)(UNUM32, UNUM32, UNUM32);
typedef UNUM32 (__stdcall *T_PDUGetEventItem)(UNUM32, UNUM32, PDU_EVENT_ITEM **);
typedef UNUM32 (__stdcall *T_PDUDestroyItem)(void *);
typedef UNUM32 (__stdcall *T_PDURegisterEventCallback)(UNUM32, UNUM32, PDU_CALLBACK);
typedef UNUM32 (__stdcall *T_PDUIoCtl)(UNUM32, UNUM32, UNUM32, PDU_DATA_ITEM *, PDU_DATA_ITEM **);
typedef UNUM32 (__stdcall *T_PDUGetVersion)(UNUM32, PDU_VERSION_DATA *);

#endif
