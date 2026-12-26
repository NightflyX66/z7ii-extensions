/* SPDX-License-Identifier: MIT */
#ifndef Z72_SKIN_SOFTENING_H
#define Z72_SKIN_SOFTENING_H

#include <stdint.h>

enum { SKIN_OFF, SKIN_LOW, SKIN_STANDARD, SKIN_HIGH, SKIN_LEVELS };
enum z72_skin_result {
    SKIN_APPLIED, SKIN_BUSY, SKIN_NO_MATCH, SKIN_UNSUPPORTED, SKIN_NO_CHANGE, SKIN_RESULTS
};
enum { Z72_SKIN_FACE_LIMIT=3 };

struct z72_skin_face { unsigned x,y,w,h; };
struct z72_skin_faces {
    uint32_t width,height,count;
    struct z72_skin_face face[Z72_SKIN_FACE_LIMIT];
};

struct z72_skin_surface {
    unsigned char *y;
    const unsigned char *uv;
    uint32_t width, height, pitch_y, pitch_uv;
    int cached_y, cached_uv;
};

int z72_skin_install(void);
uint32_t z72_skin_level(void);
void z72_skin_set_level(uint32_t level);
void z72_skin_jpeg(uint32_t owner,const struct z72_skin_surface *image);
int z72_skin_read_faces(uint32_t block,struct z72_skin_faces *faces);
enum z72_skin_result z72_skin_filter(const struct z72_skin_surface *image,struct z72_skin_faces *faces,
                                    uint32_t strength,uint32_t settings,uint32_t mapping,uint32_t *elapsed_us);
struct z72_skin_peer;
void z72_skin_slave_jpeg(struct z72_skin_peer *peer,uint32_t request,uint32_t owner,uint32_t settings,
                        const struct z72_skin_surface *image);
void z72_skin_slave_skip(struct z72_skin_peer *peer,uint32_t request,enum z72_skin_result result);

#endif
