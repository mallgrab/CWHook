"""Alt+F7 in the x64 BlackOpsColdWar_dump2 IDB (IDA Pro 9.3).

Annotate the native targets used by theater.cpp and demo_mode.cpp. Names are
descriptive, not original symbols. Hex-Rays is optional for everything except
local variables. Re-running fills missing annotations; no database is saved.
"""

import hashlib

import ida_auto
import ida_bytes
import ida_frame
import ida_funcs
import ida_ida
import ida_idaapi
import ida_kernwin
import ida_name
import ida_nalt
import ida_typeinf as ti
import ida_ua

try:
    import ida_hexrays as hx
except ImportError:
    hx = None


# Size (or known extent for partial structures), then (byte offset, name,
# C type, optional field comment). Fixed offsets leave unknown ranges empty.
STRUCTS = {
    "CW_Vec3": (0xC, [
        (0, "x", "float"), (4, "y", "float"), (8, "z", "float"),
    ]),
    "CW_Angles": (0xC, [
        (0, "pitch", "float"), (4, "yaw", "float"), (8, "roll", "float"),
    ]),
    "CW_Axis": (0x24, [
        (0, "forward", "CW_Vec3"), (0xC, "left", "CW_Vec3"), (0x18, "up", "CW_Vec3"),
    ]),
    "CW_Transform": (0x30, [
        (0, "axis", "CW_Axis"), (0x24, "origin", "CW_Vec3"),
    ]),
    "CW_Quat": (0x10, [
        (0, "xyz", "CW_Vec3"), (0xC, "w", "float"),
    ]),
    "CW_DemoFileHandle": (0x20, [
        (0, "buffer", "void *"), (8, "size", "unsigned int"),
        (0xC, "offset", "unsigned int"), (0x10, "handle", "unsigned __int64"),
        (0x18, "ioMethod", "unsigned int"), (0x1C, "unknown1C", "unsigned int"),
    ]),
    "CW_DemoServer": (0x1A615, [
        (0x1824E, "startupAllowed", "bool"),
        (0x18250, "startupCompleted", "bool"),
        (0x18251, "startupDeferred", "bool"),
        (0x1A614, "serverTickFlag", "unsigned char"),
    ]),
    "CW_DemoSummary": (8, [
        (0, "startTimeMs", "int"), (4, "endTimeMs", "int"),
    ]),
    "CW_DemoKeyframe": (0x4C, [
        (0xC, "snapshotTimeMs", "int", "Server time. Negative means unused or evicted."),
    ]),
    "CW_FreeCameraPose": (0x18, [
        (0, "position", "CW_Vec3"), (0xC, "angles", "CW_Angles"),
    ]),
    "CW_DemoPlayback": (0x1032934, [
        (0x30, "ready", "bool"), (0x34, "localClientNum", "int"),
        (0x38, "suppressPause", "bool", "When set, Demo_IsPaused returns false."),
        (0x3C, "playbackSpeed", "float"),
        (0x64, "preJumpHandle", "unsigned int", "Passed to RVA 0xB9F56E0 before snapshot restore."),
        (0x87CD68, "keyframeData", "void *"),
        (0x87CD70, "keyframes", "CW_DemoKeyframe[250]"),
        (0x8817B4, "lastJumpIndex", "int"), (0x8817B8, "jumpCount", "int"),
        (0x881940, "completed", "bool"),
        (0xAC0370, "cameraMode", "int", "2 with freeCameraMode == 0: standard free camera."),
        (0xAC0374, "freeCameraMode", "int"),
        (0x103291C, "freeCamera", "CW_FreeCameraPose"),
    ]),
    "CW_ViewFrame": (0x40, [
        (0, "tanHalfFovX", "float"), (4, "tanHalfFovY", "float"),
        (8, "scaledY", "float"), (0xC, "horizontalFovDegrees", "float"),
        (0x10, "origin", "CW_Vec3"), (0x1C, "axis", "CW_Axis"),
    ]),
    "CW_Lens": (0xC, [
        (0, "focalLengthMm", "float"), (4, "focusDistanceInches", "float"),
        (8, "fStop", "float"),
    ]),
    "CW_Refdef": (0x57255C, [
        (0x24, "view", "CW_ViewFrame"),
        (0x80, "flags", "unsigned int", "DoF mask 0x30000: 0 off, 0x10000 manual."),
        (0x84, "lens", "CW_Lens"), (0xD0, "projectionTanHalfFovY", "float"),
        (0xE8, "timeMs", "int"),
        (0x32B, "suppressWeaponHud", "bool"),
        (0x5721E0, "volumeSampleData", "unsigned char[1]"),
        (0x57254C, "lightIndex", "unsigned int", "Stride 0x824 in the active volume."),
        (0x572558, "volumeIndex", "unsigned int", "Volume stride 0x26A0."),
    ]),
    "CW_ViewParms": (0x250, [
        (0x200, "origin", "CW_Vec3"), (0x20C, "originW", "float"),
        (0x210, "axis", "CW_Axis"),
    ]),
    "CW_SceneFrame": (0xA39F60, [
        (0xA39F48, "timeMs", "int"), (0xA39F4C, "timeSeconds", "float"),
        (0xA39F50, "previousTimeSeconds", "float"), (0xA39F54, "viewOrigin", "CW_Vec3"),
    ]),
    "CW_VolumetricFog": (0x44, [
        (0, "params", "float[3]"),
        (0xC, "scaledValue", "float", "Scaled by a renderer dvar, then clamped to [7, 255]."),
        (0x10, "coefficientsA", "CW_Vec3", "First RGB triplet scaled by the density control."),
        (0x1C, "param1C", "float"),
        (0x20, "coefficientsB", "CW_Vec3", "Second RGB triplet scaled by the density control."),
        (0x2C, "param2C", "float"), (0x30, "params30", "float[5]"),
    ]),
    "CW_FogSample": (0x94, [
        (0x50, "fog", "CW_VolumetricFog"),
    ]),
    "CW_SecondaryAtmosphereSample": (0x94, [
        (0x28, "params", "float[10]"),
    ]),
    "CW_Scene": (0x14917, [
        (0x9C8, "fog", "CW_VolumetricFog"),
        (0xA70, "secondaryAtmosphere", "float[10]"),
        (0x14916, "volumetricLightingEnabled", "bool"),
    ]),
    "CW_GlobalLightSettings": (0x824, [
        (0, "sunYaw", "float"), (4, "sunPitch", "float"),
        (8, "unknown08", "unsigned int[2]"),
        (0x10, "sunColor", "CW_Vec3"), (0x1C, "sunIntensity", "float", "Linear; exposure scales by 2^stops."),
        (0x20, "unknown20", "unsigned char[0x68]"),
        (0x88, "blockA", "unsigned char[0x200]"),
        (0x288, "unknown288", "unsigned char[0x1C]"),
        (0x2A4, "blockB", "unsigned char[0x200]"),
        (0x4A4, "unknown4A4", "unsigned char[0x290]"),
        (0x734, "fog", "CW_VolumetricFog"),
        (0x778, "unknown778", "unsigned char[0x64]"),
        (0x7DC, "secondaryAtmosphere", "float[10]"),
        (0x804, "unknown804", "unsigned char[0x20]"),
    ]),
    "CW_PlayerState": (0x170D, [
        (0, "flags", "unsigned int"), (0x10, "flags10", "unsigned __int64"),
        (0xE0C, "placementInput", "unsigned char[1]"),
        (0xE60, "stateE60", "int"), (0xE74, "weaponState", "int"),
        (0xF18, "weaponFlags", "unsigned int"), (0xF1C, "weaponFlags2", "unsigned int"),
        (0xFB8, "weaponStateFB8", "int"), (0xFBC, "flagsFBC", "unsigned char"),
        (0x1148, "hudFraction", "float"), (0x1150, "adsFraction", "float"),
        (0x170C, "definitionIndex", "unsigned char", "0xFF means no definition in RVA 0x9D2E380."),
    ]),
    "CW_ClientGlobals": (0x8C6C91, [
        (0x26370, "weaponHudMode", "unsigned char"),
        (0x26E58, "refdef", "CW_Refdef"),
        (0x59C770, "localClientNum", "int"), (0x59D57C, "viewAngles", "CW_Angles"),
        (0x59D7D8, "suppressWeaponHud", "bool"),
        (0x5B2650, "frameClientIndex", "short"),
        (0x5B9C60, "weaponPitch", "float"), (0x5B9C64, "weaponYaw", "float"),
        (0x5B9C70, "predictedPlayerState", "CW_PlayerState"),
        (0x5BCF30, "timeMs", "int", "Theater elapsed time = timeMs - demo summary startTimeMs."),
        (0x5C14C4, "lastWeaponPitch", "float"), (0x5C98C4, "lastWeaponYaw", "float"),
        (0x5DB294, "adsAdjustedAngles", "CW_Angles"), (0x5DB2A0, "additionalAngles", "CW_Angles"),
        (0x5DB2AC, "angleOffsetA", "CW_Angles"), (0x5DB2B8, "angleOffsetB", "CW_Angles"),
        (0x5DB380, "motionOutput", "unsigned char[0xC]"), (0x5DB38C, "weaponDefOffset", "CW_Vec3"),
        (0x8C2860, "placementData", "unsigned char[0xFD]"),
        (0x8C43D8, "frameReferenceTimeMs", "int"),
        (0x8C6C90, "weaponMotion", "unsigned char[1]"),
    ]),
    "CW_WeaponDef": (0x13F4, [
        (0xA4, "placementOffset", "CW_Vec3"), (0x13F3, "usePlacementOffset", "bool"),
    ]),
    "CW_WeaponPlacementState": (0x30, [
        (0x18, "localOrigin", "CW_Vec3"), (0x24, "localAngles", "CW_Angles"),
    ]),
    "CW_LUIRect": (0x10, [
        (0, "left", "float"), (4, "top", "float"), (8, "right", "float"), (0xC, "bottom", "float"),
    ]),
    "CW_LUIElement": (0x118, [
        (0x10, "nextSibling", "struct CW_LUIElement *"), (0x18, "firstChild", "struct CW_LUIElement *"),
        (0x4C, "flags", "unsigned int", "Observed: 0x80000 on killfeed rows; 0x2000000 on transport layers."),
        (0xC8, "bounds", "CW_LUIRect", "Virtual layout units."), (0x106, "alpha", "unsigned char"),
        (0x110, "renderCallback", "void *", "RVAs: text 0xA1FEAB0, image 0xA1F40A0, transport 0xA1C0770."),
    ]),
    "CW_LocalSessionOwner": (0x3C, [
        (0x38, "state", "unsigned int", "Local teardown checks for states 1 through 6."),
    ]),
    "CW_FrameBucketRange": (8, [
        (0, "bucketCount", "int"), (4, "widthMs", "unsigned int"),
    ]),
}


# RVA: (code length, SHA-256 prefix of the entire body, prototype, IDA comment).
# Old IDBs sometimes have no input SHA-256. These ranges contain no image VAs.
FUNCTIONS = {
    0x8C4B8F0: (0x168, "3a93fda90c335bf2",
        "void __fastcall CG_ClientFrame(CW_ClientGlobals *cg)",
        "Records frame time deltas. Theater samples cg->timeMs here after the native update."),
    0x7265B30: (0x59, "1fa9225235d0e0e7",
        "void __fastcall Demo_JumpToFrame(int keyframeIndex)",
        "Restore a cached snapshot by slot, not by milliseconds. Writes lastJumpIndex and increments jumpCount."),
    0x72EF040: (0x82, "6876b51483f2d38d",
        "void __fastcall Demo_SetPlaybackSpeed(float playbackSpeed)",
        "Updates the playback rate. Normal playback is 1.0; the argument arrives in XMM0."),
    0x7265880: (0x4B, "5858a8b1c493854d",
        "bool __fastcall Demo_IsPaused(void)",
        "Checks playback, the pause dvar and the playback context's pause suppression flag."),
    0x8CC6160: (0xA5, "0c0f6dde6604380a",
        "unsigned __int64 __fastcall R_SceneView(CW_Refdef *refdef)",
        "Consumes view origin, axes and scene time. Theater reapplies the sampled camera before this call."),
    0x8CC8300: (0x4A, "eefb045ede25df0c",
        "CW_ViewParms *__fastcall R_BuildView(CW_Refdef *refdef)",
        "Builds view parameters or returns NULL. Projection uses refdef +0x24/+0x28; lens flags are at +0x80."),
    0x8CFC800: (0x388, "b5af4882d731a93a",
        "void __fastcall R_Atmosphere(CW_Scene *scene, const CW_Refdef *refdef)",
        "Samples the active lighting volume. Clears both fog RGB coefficient triplets when volumetrics are off."),
    0x8C790F0: (0x9FA, "267cbd8467821c67",
        "CW_GlobalLightSettings *__fastcall R_CopyLight(CW_GlobalLightSettings *dest, const CW_GlobalLightSettings *src)",
        "Copies one lighting record. Return site RVA 0x8CBB76C consumes the temporary sun settings."),
    0x52686F0: (0x3ED, "255bbb3c940b6e8f",
        "void __fastcall CG_WeaponPlacement(CW_ClientGlobals *cg, const CW_WeaponPlacementState *state, "
        "const CW_Transform *baseTransform, CW_Angles *outAngles, CW_Vec3 *outOrigin, CW_Quat *outRotation)",
        "Transforms the local viewmodel pose. Theater offsets outOrigin along the view axes after placement."),
    0x91A5B80: (0xB4, "4fb466d5bec6f119",
        "bool __fastcall CG_ModelHidden(CW_ClientGlobals *cg, float *outAdsBlend)",
        "Computes ADS blend. Viewmodel submission tests the boolean at return RVAs 0x547E266 and 0x51F4EEC."),
    0x91AF620: (0x1AD, "9435b0890d2e1686",
        "bool __fastcall CG_ShouldDrawWeaponHud(CW_ClientGlobals *cg, const CW_PlayerState *playerState)",
        "Visibility query, including the native reticle pass at return RVA 0x911B50F, separate from LUI."),
    0xADE0400: (0xD0, "a88381f64d446dc9",
        "void __fastcall LUI_DrawRoot(int localClientNum, void *drawContext, CW_LUIElement *root, void *luaVM)",
        "Draws the widget tree. Theater masks selected branches by alpha and restores them on return."),
    0xCAF8050: (0x47, "e93a8587030695e0",
        "void __fastcall Com_LocalShutdown(void)",
        "Local shutdown can return early. At quit (return RVA 0xCC55909), check the owner's state before CRT teardown."),
}


GLOBALS = {
    0x117B5F80: "int g_demoState",
    0x117B5F90: "CW_DemoServer *g_demoServer",
    0x117B5F98: "CW_DemoPlayback *g_demoPlayback",
    0x11814F20: "CW_DemoSummary g_demoSummary",
    0x117B5D60: "void *g_demoPauseDvar",
    0x18A5C7F8: "unsigned int g_sessionMode",
    0x11280030: "int g_frameDeltaHistoryMs[256]",
    0x11280430: "unsigned int g_frameDeltaWriteIndex",
    0x11282440: "unsigned int g_frameSampleCount",
    0x1128249C: "unsigned short g_frameDeltaHistogram[42]",
    0x1128281C: "int g_lastFrameDeltaMs",
    0x11282820: "int g_firstFrameTimeMs",
    0x11282824: "int g_lastFrameTimeMs",
    0x11282828: "int g_firstFrameTickMs",
    0x1128282C: "int g_lastFrameTickMs",
    0xD7BE3A8: "const CW_FrameBucketRange g_frameBucketRanges[4]",
    0x115A1C38: "CW_SceneFrame *g_sceneFrame",
    0x133B5D88: "void *g_volumetricScaleDvar",
    0x139F46A0: "void *g_luiDrawContext",
    0x1A61A520: "CW_LocalSessionOwner g_localSessionOwner",
    0x1A981FE0: "void *g_localShutdownDependency",
}

GLOBAL_COMMENTS = {
    0x117B5F80: "Demo state: 0 idle, 1 recording, 2 playback.",
    0x117B5F98: "Playback context pointer. Standard free camera: ready && cameraMode == 2 && freeCameraMode == 0.",
    0x11814F20: "Recording clock in server milliseconds. Elapsed time is cg->timeMs minus startTimeMs.",
    0x18A5C7F8: "Session mode: network bits 0xF0; 0x20 is online. Game mode is the value shifted right by 12.",
}


# Call-site types only. Some IDBs infer extra integer arguments in place of
# XMM inputs or miss stack arguments. Bad guesses for snapshot restore and
# the client predicates can prevent decompilation of their callers entirely.
READ_BOOL = "bool __fastcall readBool(const void *dvar)"
CHECK_CLIENT = "bool __fastcall checkClient(int localClientNum)"
SAMPLE = ("void __fastcall sample({0} *out, const void *world, const void *sampleData, unsigned int lightIndex, "
          "const CW_Vec3 *origin, const CW_Vec3 *forward, void *context, const {0} *input)")
CALL_TYPES = {
    0x7265B30: {0x34: "void __fastcall restoreSnapshot(const CW_DemoKeyframe *keyframe, void *keyframeData)"},
    0x7265880: {0x1E: READ_BOOL},
    0x8CC8300: {0x10: READ_BOOL},
    0xCAF8050: {0xB: READ_BOOL},
    0x8CFC800: {0x112: SAMPLE.format("CW_FogSample"), 0x307: SAMPLE.format("CW_SecondaryAtmosphereSample")},
    0x91AF620: {
        0x70: CHECK_CLIENT, 0xF3: CHECK_CLIENT,
        0x17A: "const void *__fastcall getDefinition(int definitionIndex)",
    },
    0x91A5B80: {0x6F: "float __fastcall blend(const CW_PlayerState *ps, unsigned __int64 weapon, float adsFraction, bool mode)"},
    0x52686F0: {0x283: "void __fastcall offsets(const CW_PlayerState *ps, float adsFraction, const void *data, "
                       "const void *input, CW_Angles *angleOffset, CW_Vec3 *originOffset)"},
}


# Hex-Rays definition offset and storage, not autogenerated vN names. Only
# label values with an identified role; compiler scratch registers are omitted.
REGISTERS = {
    0x8C4B8F0: {
        (0x21, "rbx"): "frameDeltaMs", (0x35, "rax"): "frameClientIndex",
        (0x47, "rcx"): "clientByteOffset", (0xA7, "r11"): "absoluteDeltaMs",
        (0xAA, "rdx"): "bucketRange", (0xAD, "rcx"): "rangeEndMs",
        (0xAF, "r10"): "bucketsSeen", (0xB2, "r9"): "rangeIndex",
        (0xB5, "r8"): "bucketWidthMs", (0xB9, "rsi"): "rangeStartMs",
        (0xBB, "rax"): "bucketsInRange", (0xBD, "rbp"): "firstBucket",
        (0xFE, "rax"): "histogramIndex", (0x14F, "rax"): "sampleTickMs",
    },
    0x7265B30: {(0xE, "rbx"): "snapshotSlot"},
    0x8CC6160: {
        (0x38, "rdx"): "sceneFrame", (0x5A, "rcx"): "viewTimeMs", (0x60, "rax"): "previousTimeSeconds",
    },
    0x8CC8300: {(0x35, "rbx"): "viewParms"},
    0x8CFC800: {
        (0x29, "r10"): "lightIndex", (0x58, "rcx"): "volumeTable", (0x5C, "r9"): "lightByteOffset",
        (0xBC, "rcx"): "fogSampleContext", (0x11C, "rax"): "coefficientAZ",
        (0x11F, "xmm1"): "coefficientsBXY", (0x143, "rax"): "coefficientBZ",
        (0x1A5, "zf"): "volumetricsDisabled", (0x1FE, "r9"): "secondaryLightIndex",
        (0x21A, "rdx"): "secondaryLightByteOffset", (0x21D, "rcx"): "secondaryVolumeTable",
        (0x221, "rax"): "forwardZ", (0x2BC, "rcx"): "secondarySampleContext",
    },
    0x8C790F0: {
        (0x3, "r9"): "chunksLeftB", (0x11, "r10"): "chunksLeftA",
        (0xB5, "rax"): "dstBlockA", (0xBC, "rcx"): "srcBlockA", (0xCA, "xmm0"): "firstVectorA",
        (0x11E, "rcx"): "srcBlockB", (0x16F, "rax"): "dstBlockB", (0x17D, "xmm0"): "firstVectorB",
    },
    0x52686F0: {
        (0xB5, "rax"): "localRoll", (0xDB, "rdx"): "weaponDef",
        (0x123, "xmm0"): "weaponPitch", (0x13A, "xmm1"): "weaponYaw", (0x158, "xmm14"): "adsFraction",
        (0x170, "xmm12"): "adjustedPitch", (0x175, "xmm13"): "adjustedYaw", (0x17A, "xmm14"): "adjustedRoll",
        (0x20C, "xmm6"): "pitchOffsetA", (0x227, "xmm7"): "pitchOffsetB",
        (0x237, "xmm8"): "yawOffsetA", (0x243, "xmm9"): "yawOffsetB",
        (0x24C, "xmm10"): "rollOffsetA", (0x255, "xmm11"): "rollOffsetB",
        (0x2F7, "rbx"): "originPtr", (0x32A, "xmm13"): "combinedYaw",
        (0x330, "xmm14"): "combinedRoll", (0x336, "rdi"): "rotationPtr", (0x36A, "xmm1"): "pitchYaw",
    },
    0x91A5B80: {
        (0x27, "rax"): "currentWeapon", (0x2C, "xmm6"): "adsFraction",
        (0x37, "rbx"): "weaponForBlend", (0x70, "xmm0"): "unclampedBlend", (0x7D, "cf"): "aboveThreshold",
    },
    0x91AF620: {(0x135, "rax"): "indexedDefinition", (0x194, "rax"): "shouldDraw"},
    0xADE0400: {(0x95, "rax"): "sharedManager"},
    0xCAF8050: {(0x15, "rax"): "sharedManager", (0x22, "rax"): "shutdownManager", (0x2F, "rax"): "sessionOwner"},
}

# Offsets relative to the return address. Hex-Rays can split a vector into
# several scalars; reassemble those only where all covered slots are automatic.
STACK = {
    0x52686F0: {
        -0x138: "savedRotation", -0x130: "savedOrigin",
        -0x128: "placementAngles", -0x118: "placementOrigin",
        -0x108: "originOffset", -0xF8: "angleScratch",
    },
    0x8CFC800: {
        -0x2C8: "sampleVectorA", -0x2B8: "sampleVectorB",
        -0x2A8: "fogResult", -0x208: "secondaryInput",
        -0x168: "secondaryResult", -0xC8: "fogInput",
    },
}

LOCAL_TYPES = {
    "weaponDef": "CW_WeaponDef *", "sessionOwner": "CW_LocalSessionOwner *",
    "placementAngles": "CW_Angles", "placementOrigin": "CW_Vec3",
    "sampleVectorA": "CW_Vec3", "sampleVectorB": "CW_Vec3",
    "fogResult": "CW_FogSample", "fogInput": "CW_FogSample",
    "secondaryInput": "CW_SecondaryAtmosphereSample", "secondaryResult": "CW_SecondaryAtmosphereSample",
}


def fingerprint(ea, size):
    data = ida_bytes.get_bytes(ea, size)
    return hashlib.sha256(data).hexdigest()[:16] if data else None


def check_build(base):
    if not ida_ida.inf_is_64bit() or ida_ida.inf_get_procname() != "metapc":
        raise ValueError("Expected the x64 BlackOpsColdWar_dump2 database.")
    for rva, (size, digest, _, _) in FUNCTIONS.items():
        if fingerprint(base + rva, size) != digest:
            raise ValueError(f"Different or incomplete Cold War build at RVA {rva:#x}; no changes made.")
    for rva in GLOBALS:
        if not ida_bytes.is_mapped(base + rva):
            raise ValueError(f"Missing data at RVA {rva:#x}; no changes made.")


def install_structs():
    for name, (size, fields) in STRUCTS.items():
        layout = ti.udt_type_data_t()
        layout.set_fixed()
        layout.total_size = size
        layout.pack = 1
        for offset, field, ctype, *comment in fields:
            member = ti.udm_t(field, ctype, offset * 8)
            if comment:
                member.cmt = comment[0]
            layout.push_back(member)
        saved = ti.tinfo_t()
        if not saved.get_named_type(name):
            new = ti.tinfo_t()
            if not new.create_udt(layout, ti.BTF_STRUCT) or new.set_named_type(None, name) != ti.TERR_OK:
                raise RuntimeError(f"Cannot create {name}")
            if not saved.get_named_type(name):
                raise RuntimeError(f"Cannot read back {name}")
        if not saved.is_struct() or saved.get_size() != size:
            raise ValueError(f"Incompatible local type {name}; kept existing definition.")
        for expected in layout:
            _, actual = saved.get_udm(expected.name)
            if not actual or actual.offset != expected.offset or actual.type != expected.type:
                raise ValueError(f"Incompatible member {name}.{expected.name}; kept existing definition.")


def parse(decl):
    result = ti.tinfo_t()
    name = ti.parse_decl(result, None, decl + ";", ti.PT_VAR | ti.PT_SIL | ti.PT_NO_MANGLE)
    if not name:
        raise ValueError(f"IDA could not parse {decl}")
    return name.lstrip("_"), result


def annotated(fn):
    ea = fn.start_ea
    if (ida_bytes.has_user_name(ida_bytes.get_full_flags(ea)) or ida_nalt.is_userti(ea)
            or ida_funcs.get_func_cmt(fn, False) or ida_funcs.get_func_cmt(fn, True)):
        return True
    if hx and hx.init_hexrays_plugin():
        settings = hx.lvar_uservec_t()
        return hx.restore_user_lvar_settings(settings, ea) and not settings.empty()
    return False


def separate_scene_tail(fn, base):
    # The older DB followed R_SceneView's final JMP into a separate .pdata
    # entry. Only move the three exact, unshared chunks from that analysis.
    # Keep every instruction and transfer the other tails to their real entry.
    parts = (
        (base + 0xC3ED0A0, 0x97, "2b61127cc922e5ab"),
        (base + 0xC3F1829, 0x2D, "4ddb8068e727fcb0"),
        (base + 0xC3F1D66, 0xEE1, "aeca1a737daf4b1f"),
    )
    if fn.tailqty != len(parts) or annotated(fn):
        return
    for start, size, digest in parts:
        part = ida_funcs.get_fchunk(start)
        # IDA marks the switch's generated default label as a user name.
        default = start == parts[1][0] and ida_name.get_name(start) == f"def_{base + 0xC3ED135:X}"
        if (not part or not ida_funcs.is_func_tail(part) or part.owner != fn.start_ea
                or part.refqty != 1 or part.start_ea != start or part.end_ea != start + size
                or fingerprint(start, size) != digest or ida_nalt.is_userti(start)
                or (not default and ida_bytes.has_user_name(ida_bytes.get_full_flags(start)))):
            return
    entry, length, _ = parts[0]
    if not ida_funcs.remove_func_tail(fn, entry):
        return
    if not ida_funcs.add_func(entry, entry + length):
        ida_funcs.append_func_tail(fn, entry, entry + length)
        return
    owner = ida_funcs.get_func(entry)
    for start, size, _ in parts[1:]:
        if ida_funcs.append_func_tail(owner, start, start + size):
            ida_funcs.remove_func_tail(fn, start)


def prepare_function(ea, rva, size):
    end = ea + size
    fn = ida_funcs.get_func(ea)
    split = None
    if fn and fn.start_ea != ea:
        # Older analysis follows a tail jump across RET + three INT3s. The
        # two independent .pdata entries are [5AC0,5B2D) and [5B30,5B89).
        prev = ea - 0x70
        if (rva != 0x7265B30 or fn.start_ea != prev or fn.end_ea != end
                or fingerprint(prev, 0x70) != "941f1658803e662c" or annotated(fn)):
            raise ValueError(f"inside another function at {fn.start_ea:#x}")
        split = prev
    elif fn and fn.end_ea != end:
        raise ValueError(f"unexpected function end {fn.end_ea:#x}")
    elif fn and rva == 0x8CC6160 and fn.tailqty:
        separate_scene_tail(fn, ea - rva)

    if not fn or split:
        following = ida_funcs.get_next_fchunk(ea)
        if following and following.start_ea < end:
            raise ValueError(f"overlapping chunk at {following.start_ea:#x}")
        if not ida_ua.create_insn(ea):
            raise ValueError("cannot define entry instruction")
        if split and not ida_funcs.set_func_end(split, ea - 3):
            raise ValueError("cannot separate the tail jump")
        if not ida_funcs.add_func(ea, end):
            if split:
                ida_funcs.set_func_end(split, end)
            raise ValueError("cannot define function")

    # A partially analysed PE may only have its first instruction defined.
    # Limit analysis to this body rather than waiting on the entire game.
    if ida_bytes.next_unknown(ea, end) != ida_idaapi.BADADDR or not fn or split:
        if not ida_auto.plan_and_wait(ea, end):
            raise KeyboardInterrupt
    fn = ida_funcs.get_func(ea)
    if not fn or fn.start_ea != ea or fn.end_ea != end:
        raise ValueError("IDA changed the expected function bounds")
    # R_Atmosphere: lea rbp,[rsp-1F0h]; sub rsp,2F0h. The older
    # analysis puts RBP at RSP+F0h, overlapping two distinct samples.
    if (rva == 0x8CFC800 and fn.flags & ida_funcs.FUNC_FRAME
            and fn.frsize - fn.fpd == 0xF0 and ida_frame.frame_off_retaddr(fn) == 0x308
            and not annotated(fn)):
        if not ida_frame.update_fpd(fn, fn.frsize - 0x100):
            raise ValueError("cannot correct the atmosphere frame pointer")
    return fn


def safe_data_range(ea, size):
    """Do not truncate an array or consume an analyst's adjacent annotations."""
    at = ea
    while at < ea + size:
        flags = ida_bytes.get_full_flags(at)
        if ida_bytes.is_code(flags) or ida_bytes.is_tail(flags) or ida_bytes.get_item_end(at) > ea + size:
            return False
        if at != ea and (ida_bytes.has_user_name(flags) or ida_bytes.has_cmt(flags)
                         or ida_bytes.has_extra_cmts(flags) or ida_nalt.is_userti(at)):
            return False
        at = ida_bytes.get_item_end(at)
    return True


def annotate_symbol(ea, name, tif):
    current = ida_name.get_name(ea)
    if current != name:
        if ida_bytes.has_user_name(ida_bytes.get_full_flags(ea)):
            print(f"  Keeping {current} at {ea:#x} (suggested {name})")
        elif not ida_name.set_name(ea, name, ida_name.SN_NOWARN | ida_name.SN_NON_AUTO):
            raise ValueError(f"cannot assign name {name}")
    old = ti.tinfo_t()
    if ida_nalt.get_tinfo(old, ea):
        if str(old) == str(tif):
            return
        if ida_nalt.is_userti(ea):
            print(f"  Keeping existing type for {name}: {old}")
            return
    if not ti.apply_tinfo(ea, tif, ti.TINFO_DEFINITE):
        raise ValueError(f"cannot apply {tif}")


def name_locals(ea, rva):
    hx.mark_cfunc_dirty(ea, False)
    failure = hx.hexrays_failure_t()
    cf = hx.decompile(ea, failure)
    if not cf:
        raise ValueError(f"Hex-Rays: {failure.desc()} at {failure.errea:#x}")
    variables = cf.get_lvars()
    used = {v.name for v in variables}
    fn = ida_funcs.get_func(ea)
    retaddr = ida_frame.frame_off_retaddr(fn) + cf.get_stkoff_delta()
    slots = STACK.get(rva, {})
    if rva == 0x8CFC800 and fn.frsize - fn.fpd != 0x100:
        print("  Keeping custom atmosphere frame; skipping stack variables.")
        slots = {}
    changed = 0
    for var in variables:
        if var.is_arg_var or var.has_user_name or not var.name:
            continue
        if var.is_reg_var():
            reg = hx.get_mreg_name(var.get_reg1(), 8).split("_")[0]
            name = REGISTERS[rva].get((var.defea - ea, reg))
        elif var.is_stk_var():
            name = slots.get(var.get_stkoff() - retaddr)
        else:
            continue
        if not name or (name in used and name != var.name):
            continue
        info = hx.lvar_saved_info_t()
        info.ll = var
        info.name = name
        flags = hx.MLI_NAME
        if name in LOCAL_TYPES and not var.has_user_type:
            _, tif = parse(LOCAL_TYPES[name] + " localValue")
            if var.is_stk_var():
                start = var.get_stkoff()
                end = start + tif.get_size()
                if any(v.is_stk_var() and v.has_user_info and v.get_stkoff() < end
                       and v.get_stkoff() + v.width > start for v in variables):
                    continue
            if var.accepts_type(tif):
                flags |= hx.MLI_TYPE
                info.type = tif
                info.size = tif.get_size()
        if name == var.name and flags == hx.MLI_NAME:
            continue
        if not hx.modify_user_lvar_info(ea, flags, info):
            raise ValueError(f"cannot save local {name}")
        used.add(name)
        changed += 1
    if changed:
        hx.mark_cfunc_dirty(ea, False)
    return changed


def annotate():
    base = ida_nalt.get_imagebase()
    check_build(base)
    install_structs()
    report = {"structs": len(STRUCTS), "functions": 0, "globals": 0, "locals_renamed": 0, "skipped": []}

    def skip(rva, reason):
        message = f"RVA {rva:#x}: {reason}"
        print("  Skipped " + message)
        report["skipped"].append(message)

    for rva, decl in GLOBALS.items():
        name, tif = parse(decl)
        ea = base + rva
        try:
            if not safe_data_range(ea, tif.get_size()):
                raise ValueError(f"{name} overlaps data or annotations")
            annotate_symbol(ea, name, tif)
            if rva in GLOBAL_COMMENTS and not ida_bytes.get_cmt(ea, False):
                ida_bytes.set_cmt(ea, GLOBAL_COMMENTS[rva], False)
            report["globals"] += 1
        except ValueError as error:
            skip(rva, error)

    targets = []
    for rva, (size, _, decl, comment) in FUNCTIONS.items():
        name, tif = parse(decl)
        ea = base + rva
        try:
            fn = prepare_function(ea, rva, size)
            annotate_symbol(ea, name, tif)
            if not ida_funcs.get_func_cmt(fn, False):
                ida_funcs.set_func_cmt(fn, comment, False)
            for offset, signature in CALL_TYPES.get(rva, {}).items():
                call = ea + offset
                if not ida_nalt.get_op_tinfo(ti.tinfo_t(), call, 0):
                    _, callee = parse(signature)
                    if not ida_nalt.set_op_tinfo(call, 0, callee):
                        skip(rva + offset, "could not set call type")
            targets.append(rva)
            report["functions"] += 1
        except ValueError as error:
            skip(rva, error)

    if hx and hx.init_hexrays_plugin():
        for rva in targets:
            if rva in REGISTERS:
                try:
                    report["locals_renamed"] += name_locals(base + rva, rva)
                except (ValueError, hx.DecompilationFailure) as error:
                    skip(rva, error)
    else:
        print("  Hex-Rays unavailable; skipped local variables.")
    return report


if __name__ == "__main__":
    with ida_kernwin.disabled_script_timeout_t():
        result = annotate()
    ida_kernwin.refresh_idaview_anyway()
    print("[Cold War Theater]", result)
