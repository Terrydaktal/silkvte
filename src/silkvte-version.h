/* SPDX-License-Identifier: LGPL-3.0-or-later */
#pragma once

#include <vte/vte.h>

/* Private diagnostic entry point. The public VTE version and ABI stay upstream. */
G_BEGIN_DECLS
_VTE_PUBLIC const char* silkvte_get_build_identity(void);
G_END_DECLS
