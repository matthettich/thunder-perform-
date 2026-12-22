// The one configuration of dr_flac and dr_mp3, read by the file that compiles them (dr_impl.c) and the file that calls
// them (audiodecode.cpp): the options change the size of their structures, so the two must see the same ones. The
// library decodes from memory only (the app opens its own files). dr_flac.h and dr_mp3.h are unchanged copies from
// github.com/mackron/dr_libs at commit dfbebc36e7a17a0f9511798c1bd77d96f0e74413 (public domain or MIT-0, see
// LICENSE.dr_libs).
#ifndef TP_SESSION_DR_CONFIG_H
#define TP_SESSION_DR_CONFIG_H
#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_OGG
#define DR_MP3_NO_STDIO
#define DR_MP3_FLOAT_OUTPUT
#endif
