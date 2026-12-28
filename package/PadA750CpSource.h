/* Generated from the target A750 profile and A7xx XML. */
#pragma once
#include <stdint.h>
#define PAD_CP_GBIF_HALT 0x3c45u
#define PAD_CP_GBIF_SCACHE_CNTL0 0x3c01u
#define PAD_CP_GBIF_SCACHE_CNTL1 0x3c02u
#define PAD_CP_RBBM_GBIF_HALT 0x16u
#define PAD_CP_RBBM_INT_0_MASK 0x38u
#define PAD_CP_RBBM_INT_0_STATUS 0x201u
#define PAD_CP_RBBM_GBIF_CLIENT_QOS_CNTL 0x11u
#define PAD_CP_RBBM_PERFCTR_GPU_BUSY_MASKED 0x50bu
#define PAD_CP_RBBM_PERFCTR_CNTL 0x500u
#define PAD_CP_RBBM_INTERFACE_HANG_INT_CNTL 0x1fu
#define PAD_CP_RBBM_STATUS 0x210u
#define PAD_CP_RBBM_STATUS3 0x213u
#define PAD_CP_UCHE_GBIF_GX_CONFIG 0xe3au
#define PAD_CP_UCHE_TRAP_BASE 0xe09u
#define PAD_CP_UCHE_WRITE_THRU_BASE 0xe07u
#define PAD_CP_UCHE_GMEM_RANGE_MIN 0xe0bu
#define PAD_CP_UCHE_GMEM_RANGE_MAX 0xe0du
#define PAD_CP_UCHE_CACHE_WAYS 0xe17u
#define PAD_CP_UCHE_CMDQ_CONFIG 0xe3cu
#define PAD_CP_UCHE_CLIENT_PF 0xe19u
#define PAD_CP_CP_AHB_CNTL 0x98du
#define PAD_CP_CP_APRIV_CNTL 0x844u
#define PAD_CP_CP_BV_APRIV_CNTL 0xad0u
#define PAD_CP_CP_PROTECT 0x850u
#define PAD_CP_CP_PROTECT_CNTL 0x84fu
#define PAD_CP_CP_SQE_INSTR_BASE 0x830u
#define PAD_CP_CP_SQE_CNTL 0x808u
#define PAD_CP_CP_BV_RB_RPTR_ADDR 0xa98u
#define PAD_CP_CP_RB_RPTR 0x806u
#define PAD_CP_CP_RB_WPTR 0x807u
#define PAD_CP_CP_HW_FAULT 0x821u
#define PAD_CP_CP_PROTECT_STATUS 0x824u
#define PAD_CP_RB_CMP_DBG_ECO_CNTL 0x8e28u
#define PAD_CP_TPL1_DBG_ECO_CNTL1 0xb602u
#define PAD_CP_RBBM_CLOCK_CNTL_GLOBAL 0xadu
#define PAD_CP_RBBM_CGC_GLOBAL_LOAD_CMD 0x11eu
#define PAD_CP_RBBM_CGC_P2S_TRIG_CMD 0x11fu
#define PAD_CP_RBBM_CGC_P2S_STATUS 0x122u
#define PAD_CP_RBBM_INT_CLEAR_CMD 0x37u
#define PAD_CP_RBBM_SW_RESET_CMD 0x43u
#define PAD_CP_CP_APERTURE_CNTL_HOST 0xa00u
#define PAD_CP_RB_NC_MODE_CNTL 0x8e08u
#define PAD_CP_TPL1_NC_MODE_CNTL 0xb604u
#define PAD_CP_SP_NC_MODE_CNTL 0xae02u
#define PAD_CP_GRAS_NC_MODE_CNTL 0x8602u
#define PAD_CP_UCHE_MODE_CNTL 0xe01u
#define PAD_CP_RBBM_NC_MODE_CNTL 0x534u
#define PAD_CP_A750_GMU_CGC_MODE 0x20202u
#define PAD_CP_A750_GPU_IRQ_MASK 0x33d283c2u
static const uint32_t pad_a750_cp_powerup[] = { 0xe09, 0xe0a, 0xe07, 0xe08, 0xe0b, 0xe0c, 0xe0d, 0xe0e, 0xe17, 0xe01, 0x8e08, 0x8e28, 0x8e50, 0xe3a, 0xe19, 0xb602 };
static const uint32_t pad_a750_cp_protect[] = {
    0x13fc0000,
    0x0160050b,
    0x8000050e,
    0x80000510,
    0x80000534,
    0x027405fb,
    0x87a40699,
    0x802008a0,
    0x809008ab,
    0x800408de,
    0x052c08e7,
    0x81340900,
    0x82c8098d,
    0x86f80a41,
    0x80040df0,
    0x80000e01,
    0x80200e07,
    0x830c3c00,
    0x7ffc3cc4,
    0x873c8630,
    0x80008e00,
    0x80008e08,
    0x807c8e50,
    0x8a008e80,
    0x876c9624,
    0x80009e40,
    0x80349e64,
    0x861c9e78,
    0x873ca630,
    0x8000ae02,
    0x803cae50,
    0x800cae66,
    0x800cae6f,
    0x800cb604,
    0xbffcec00,
    0x7ffcfc00,
    0x814d8400,
    0x00118454,
    0xfffd8459,
    0xfffda459,
    0xfffdc459,
    0x910df400,
    0x01edf844,
    0x8001f860,
    0x80a9f878,
    0x00000000,
    0x00000000,
    0x8001f8c0,
};
