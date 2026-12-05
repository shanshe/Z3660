#ifndef HEAP_H_
#define HEAP_H_

#include <assert.h>
#include <stdint.h>
#include <stdlib.h>

#define UNIMPLEMENTED \
    do { \
        printf("%s:%d: %s is not implemented yet\n", \
                __FILE__, __LINE__, __func__); \
        abort(); \
    } while(0)

#define HEAP_CAP_BYTES 640000

/* Real size of the rasterizer heap (in BYTES). The heap starts at
 * RTG_OFF_SOFT3D_BUFFERS (0x04300000) and the audio zone is at 0x07CE0000,
 * so there are ~57 MB free. 56 MB leaves margin without touching the audio.
 * Previously the size was stored in 4-byte words, but chunk.start is
 * uintptr_t* (8 bytes on ARM64) -> advancing `start + n` consumed n*8 real
 * bytes and the heap overflowed out of VRAM. Now everything is in bytes. */
#define HEAP_BYTES 0x03800000u

#define HEAP_CAP_WORDS (HEAP_CAP_BYTES / sizeof(uintptr_t))

extern uintptr_t *heap;
extern const uintptr_t *stack_base;

void *heap_alloc(size_t size_bytes);
void heap_free(void *ptr);
void heap_collect();
void heap_reset(void);

#define CHUNK_LIST_CAP 4096

typedef struct {
    uintptr_t *start;
    size_t size;
} Chunk;

typedef struct {
    size_t count;
    Chunk chunks[CHUNK_LIST_CAP];
} Chunk_List;

extern Chunk_List alloced_chunks;
extern Chunk_List freed_chunks;
extern Chunk_List tmp_chunks;

void chunk_list_insert(Chunk_List *list, void *start, size_t size);
void chunk_list_merge(Chunk_List *dst, const Chunk_List *src);
void chunk_list_dump(const Chunk_List *list, const char *name);
int chunk_list_find(const Chunk_List *list, uintptr_t *ptr);
void chunk_list_remove(Chunk_List *list, size_t index);

#endif // HEAP_H_
