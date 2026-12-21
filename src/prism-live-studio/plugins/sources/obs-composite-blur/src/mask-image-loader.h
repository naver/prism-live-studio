// Derived from https://github.com/FiniteSingularity/obs-composite-blur, Copyright (C) FiniteSingularity, GPL-2.0

#pragma once

#include <graphics/image-file.h>

#ifdef __cplusplus
extern "C" {
#endif

struct blur_mask_loader;
struct blur_mask_loader *blur_mask_loader_create(void);
void blur_mask_loader_destroy(struct blur_mask_loader *loader);
void blur_mask_loader_shutdown(void);
void blur_mask_loader_request(struct blur_mask_loader *loader,
			      const char *path);
// Transfers CPU-only image ownership; upload/free textures in the graphics context.
gs_image_file_ex_t *blur_mask_loader_take(struct blur_mask_loader *loader);

#ifdef __cplusplus
}
#endif
