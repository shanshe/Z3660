#include <stdio.h>
#include <stdbool.h>
#include <string.h>
#include "heap.h"
#include "rtg_hal.h"
#include "rtg_memmap.h"

uintptr_t *heap = NULL;
const uintptr_t *stack_base = 0;

/* Definidos en soft3d56.c; el reset del heap necesita limpiarlos. */
extern int heap_initialized;
extern struct memory3D *firstME;

bool reachable_chunks[CHUNK_LIST_CAP] = {0};
void *to_free[CHUNK_LIST_CAP] = {0};
size_t to_free_count = 0;

Chunk_List alloced_chunks = {0};
Chunk_List freed_chunks = {
    .count = 1,
    .chunks = {
        [0] = {.start = NULL, .size = HEAP_BYTES}
    },
};
Chunk_List tmp_chunks = {0};

void heap_init(void)
{
    /* Alinear la base del heap a 8 bytes: el heap se usa para structs con
     * campos float que el compilador inicializa con stores NEON (vst1.64
     * [.. :64]) que exigen alineacion a 8. Si la base queda a 4, cualquier
     * struct alocado tras el primero falla por alineacion (Write Fault). */
    uintptr_t *start = (uintptr_t *)rtg_hal_mem_ptr(RTG_OFF_SOFT3D_BUFFERS);
    uintptr_t aligned = ((uintptr_t)start + 7u) & ~(uintptr_t)7u;
    heap = (uintptr_t *)aligned;
    /* IMPORTANTE: heap_reset() (tras un reset del 68k) deja freed_chunks.count
     * a 0. heap_init() debe restaurar count=1 con el chunk libre completo, si
     * no heap_alloc itera 0 veces y devuelve NULL -> CREATECONTEXT falla. */
    alloced_chunks.count = 0;
    tmp_chunks.count = 0;
    freed_chunks.count = 1;
    freed_chunks.chunks[0].start = (uintptr_t *)aligned;
    freed_chunks.chunks[0].size  = HEAP_BYTES;
}

/* Resetea el estado del heap tras un reset del 68k (guru + reboot del Amiga).
 * Las listas freed/alloced y heap_initialized son estado global que sobrevive
 * al reset; si no se limpia, el segundo arranque de una app (p.ej. quake tras
 * un guru) reutiliza chunks del frame anterior sobre la VRAM ya reasignada ->
 * MMmalloc escribe "WALL" fuera de los limites (heap overflow). Poner
 * heap_initialized=0 fuerza que heap_init() se re-ejecute con el rtg_base/
 * VRAM actual. */
void heap_reset(void)
{
    alloced_chunks.count = 0;
    freed_chunks.count = 0;
    tmp_chunks.count = 0;
    freed_chunks.chunks[0].start = NULL;
    freed_chunks.chunks[0].size  = 0;
    heap_initialized = 0;
    firstME = NULL;
}
void chunk_list_insert(Chunk_List *list, void *start, size_t size)
{
    if (list->count >= CHUNK_LIST_CAP) {
        printf("[HEAP] INSERT OVERFLOW list=%s count=%zu size=%zu start=%p\n",
               (list == &alloced_chunks) ? "alloced" :
               (list == &freed_chunks) ? "freed" : "tmp",
               list->count, size, start);
        assert(list->count < CHUNK_LIST_CAP);
    }
    list->chunks[list->count].start = (uintptr_t *)start;
    list->chunks[list->count].size  = size;

    for (size_t i = list->count;
            i > 0 && list->chunks[i].start < list->chunks[i - 1].start;
            --i) {
        const Chunk t = list->chunks[i];
        list->chunks[i] = list->chunks[i - 1];
        list->chunks[i - 1] = t;
    }

    list->count += 1;
}

void chunk_list_merge(Chunk_List *dst, const Chunk_List *src)
{
    dst->count = 0;

    for (size_t i = 0; i < src->count; ++i) {
        const Chunk chunk = src->chunks[i];

        if (dst->count > 0) {
            Chunk *top_chunk = &dst->chunks[dst->count - 1];

            /* Aritmetica en BYTES (char*), no en words: chunk.start es
             * uintptr_t* (8 bytes en ARM64) -> start + size como uintptr_t*
             * avanzaria size*8 bytes, doblando el consumo real. */
            if ((char *)top_chunk->start + top_chunk->size == (char *)chunk.start) {
                top_chunk->size += chunk.size;
            } else {
                chunk_list_insert(dst, chunk.start, chunk.size);
            }
        } else {
            chunk_list_insert(dst, chunk.start, chunk.size);
        }
    }
}

void chunk_list_dump(const Chunk_List *list, const char *name)
{
    printf("%s Chunks (%zu):\n", name, list->count);
    for (size_t i = 0; i < list->count; ++i) {
        printf("  start: %p, size: %zu\n",
               (void*) list->chunks[i].start,
               list->chunks[i].size);
    }
}

int chunk_list_find(const Chunk_List *list, uintptr_t *ptr)
{
    for (size_t i = 0; i < list->count; ++i) {
        if (list->chunks[i].start == ptr) {
            return (int) i;
        }
    }

    return -1;
}

void chunk_list_remove(Chunk_List *list, size_t index)
{
    assert(index < list->count);
    for (size_t i = index; i < list->count - 1; ++i) {
        list->chunks[i] = list->chunks[i + 1];
    }
    list->count -= 1;
}

void *heap_alloc(size_t size_bytes)
{
    /* Aritmetica en BYTES. Redondear a 8 bytes para mantener alineacion a 8
     * (stores NEON vst1.64 [.. :64]). IMPORTANTE: NO usar words de 4 en la
     * aritmetica de punteros: chunk.start es uintptr_t* (8 bytes en ARM64),
     * asi que avanzar `start + n` avanza n*8 bytes. Aqui guardamos size en
     * bytes y avanzamos con char* -> el avance real coincide con size_bytes. */
    size_t size = (size_bytes + 7u) & ~(size_t)7u;

    if (size > 0) {
        chunk_list_merge(&tmp_chunks, &freed_chunks);
        freed_chunks = tmp_chunks;

        for (size_t i = 0; i < freed_chunks.count; ++i) {
            const Chunk chunk = freed_chunks.chunks[i];
            if (chunk.size >= size) {
                chunk_list_remove(&freed_chunks, i);

                const size_t tail_bytes = chunk.size - size;
                chunk_list_insert(&alloced_chunks, chunk.start, size);

                if (tail_bytes > 0) {
                    chunk_list_insert(&freed_chunks,
                                      (char *)chunk.start + size,
                                      tail_bytes);
                }

                return chunk.start;
            }
        }
    }

    return NULL;
}

void heap_free(void *ptr)
{
    if (ptr != NULL) {
        const int index = chunk_list_find(&alloced_chunks, ptr);
        assert(index >= 0);
        assert(ptr == alloced_chunks.chunks[index].start);
        chunk_list_insert(&freed_chunks,
                          alloced_chunks.chunks[index].start,
                          alloced_chunks.chunks[index].size);
        chunk_list_remove(&alloced_chunks, (size_t) index);
    }
}

static void mark_region(const uintptr_t *start, const uintptr_t *end)
{
    for (; start < end; start += 1) {
        const uintptr_t *p = (const uintptr_t *) *start;
        for (size_t i = 0; i < alloced_chunks.count; ++i) {
            Chunk chunk = alloced_chunks.chunks[i];
            if (chunk.start <= p && p < (uintptr_t *)((char *)chunk.start + chunk.size)) {
                if (!reachable_chunks[i]) {
                    reachable_chunks[i] = true;
                    mark_region(chunk.start, (uintptr_t *)((char *)chunk.start + chunk.size));
                }
            }
        }
    }
}

void heap_collect()
{
    const uintptr_t *stack_start = (const uintptr_t*)__builtin_frame_address(0);
    memset(reachable_chunks, 0, sizeof(reachable_chunks));
    mark_region(stack_start, stack_base + 1);

    to_free_count = 0;
    for (size_t i = 0; i < alloced_chunks.count; ++i) {
        if (!reachable_chunks[i]) {
            assert(to_free_count < CHUNK_LIST_CAP);
            to_free[to_free_count++] = alloced_chunks.chunks[i].start;
        }
    }

    for (size_t i = 0; i < to_free_count; ++i) {
        heap_free(to_free[i]);
    }
}
