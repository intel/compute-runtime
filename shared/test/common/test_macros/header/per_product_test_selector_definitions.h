/*
 * Copyright (C) 2021-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#ifdef TESTS_GEN12LP
#include "shared/source/gen12lp/hw_info_gen12lp.h"
#define TGLLP_TYPED_TEST(method) method<typename NEO::GfxFamilyMapper<IGFX_GEN12LP_CORE>::GfxFamily>();
#define TGLLP_SUPPORTED_TEST(cmdSetBase) NEO::GfxFamilyMapper<IGFX_GEN12LP_CORE>::GfxFamily::supportsCmdSet(cmdSetBase)
#else
#define TGLLP_TYPED_TEST(method)
#define TGLLP_SUPPORTED_TEST(cmdSetBase) false
#endif
#ifdef TESTS_XE_HPG_CORE
#include "shared/source/xe_hpg_core/hw_info_xe_hpg_core.h"
#define XEHPG_TYPED_TEST(method) method<typename NEO::GfxFamilyMapper<IGFX_XE_HPG_CORE>::GfxFamily>();
#define XEHPG_SUPPORTED_TEST(cmdSetBase) NEO::GfxFamilyMapper<IGFX_XE_HPG_CORE>::GfxFamily::supportsCmdSet(cmdSetBase)
#else
#define XEHPG_TYPED_TEST(method)
#define XEHPG_SUPPORTED_TEST(cmdSetBase) false
#endif
#ifdef TESTS_XE_HPC_CORE
#include "shared/source/xe_hpc_core/hw_info_xe_hpc_core.h"
#define XEHPC_TYPED_TEST(method) method<typename NEO::GfxFamilyMapper<IGFX_XE_HPC_CORE>::GfxFamily>();
#define XEHPC_SUPPORTED_TEST(cmdSetBase) NEO::GfxFamilyMapper<IGFX_XE_HPC_CORE>::GfxFamily::supportsCmdSet(cmdSetBase)
#else
#define XEHPC_TYPED_TEST(method)
#define XEHPC_SUPPORTED_TEST(cmdSetBase) false
#endif
#ifdef TESTS_XE2_HPG_CORE
#include "shared/source/xe2_hpg_core/hw_info_xe2_hpg_core.h"
#define XE2HPG_TYPED_TEST(method) method<typename NEO::GfxFamilyMapper<IGFX_XE2_HPG_CORE>::GfxFamily>();
#define XE2HPG_SUPPORTED_TEST(cmdSetBase) NEO::GfxFamilyMapper<IGFX_XE2_HPG_CORE>::GfxFamily::supportsCmdSet(cmdSetBase)
#else
#define XE2HPG_TYPED_TEST(method)
#define XE2HPG_SUPPORTED_TEST(cmdSetBase) false
#endif
#ifdef TESTS_XE3_CORE
#include "shared/source/xe3_core/hw_info_xe3_core.h"
#define XE3_TYPED_TEST(method) method<typename NEO::GfxFamilyMapper<IGFX_XE3_CORE>::GfxFamily>();
#define XE3_SUPPORTED_TEST(cmdSetBase) NEO::GfxFamilyMapper<IGFX_XE3_CORE>::GfxFamily::supportsCmdSet(cmdSetBase)
#else
#define XE3_TYPED_TEST(method)
#define XE3_SUPPORTED_TEST(cmdSetBase) false
#endif

#ifdef TESTS_XE3P_CORE
#include "shared/source/xe3p_core/hw_info_xe3p_core.h"
#define XE3P_TYPED_TEST(method) method<typename NEO::GfxFamilyMapper<IGFX_XE3P_CORE>::GfxFamily>();
#define XE3P_SUPPORTED_TEST(cmdSetBase) NEO::GfxFamilyMapper<IGFX_XE3P_CORE>::GfxFamily::supportsCmdSet(cmdSetBase)
#else
#define XE3P_TYPED_TEST(method)
#define XE3P_SUPPORTED_TEST(cmdSetBase) false
#endif
