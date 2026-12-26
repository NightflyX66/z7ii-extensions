/* SPDX-License-Identifier: MIT */
#ifndef Z72_LENS_EXIF_NAMES_H
#define Z72_LENS_EXIF_NAMES_H

/* An explicit brand at the start of the camera's Exif LensModel. */
static const struct lens_exif_brand {
    const char *prefix,*make;
} lens_exif_brands[]={
    {"Nikkor","NIKON"},
    {"Nikon","NIKON"},
    {"Tamron","Tamron"},
    {"Sigma","Sigma"},
    {"Viltrox","Viltrox"},
    {"Tokina","Tokina"},
    {"Samyang","Samyang"},
    {"Rokinon","Rokinon"},
    {"Zeiss","ZEISS"},
    {"Carl Zeiss","ZEISS"},
    {"Voigtlander","Voigtlander"},
    {"Laowa","Laowa"},
    {"Meike","Meike"},
    {"Yongnuo","Yongnuo"},
    {"Sirui","SIRUI"},
    {"TTArtisan","TTArtisan"},
    {"7Artisans","7Artisans"},
};

#endif
