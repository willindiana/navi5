/* Navi5 host app — the two PS5 registers main.cpp's crash handler names. Never
 * read here: it stops earlier, without __ehdr_start. macOS writes the report.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
struct navi5_host_mcontext { unsigned long mc_rip, mc_rsp; };
struct navi5_host_ucontext { navi5_host_mcontext uc_mcontext; };
#define ucontext_t navi5_host_ucontext
