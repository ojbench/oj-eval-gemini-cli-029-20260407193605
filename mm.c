/*
 * mm.c - Segregated free lists with 4-byte offsets.
 */
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <unistd.h>
#include <string.h>

#include "mm.h"
#include "memlib.h"

#ifdef DRIVER
#define malloc mm_malloc
#define free mm_free
#define realloc mm_realloc
#define calloc mm_calloc
#endif

#define WSIZE       4
#define DSIZE       8
#define CHUNKSIZE  (1<<12)
#define LIST_COUNT  16

#define MAX(x, y) ((x) > (y)? (x) : (y))

#define PACK(size, alloc)  ((size) | (alloc))

#define GET(p)       (*(unsigned int *)(p))
#define PUT(p, val)  (*(unsigned int *)(p) = (val))

#define GET_SIZE(p)  (GET(p) & ~0x7)
#define GET_ALLOC(p) (GET(p) & 0x1)

#define HDRP(bp)       ((char *)(bp) - WSIZE)
#define FTRP(bp)       ((char *)(bp) + GET_SIZE(HDRP(bp)) - DSIZE)

#define NEXT_BLKP(bp)  ((char *)(bp) + GET_SIZE(((char *)(bp) - WSIZE)))
#define PREV_BLKP(bp)  ((char *)(bp) - GET_SIZE(((char *)(bp) - DSIZE)))

/* 4-byte offset macros */
#define GET_OFFSET(p)  (GET(p))
#define PUT_OFFSET(p, val) (PUT(p, val))

#define PRED_PTR(bp)   ((char *)(bp))
#define SUCC_PTR(bp)   ((char *)(bp) + WSIZE)

#define PRED(bp)       (GET_OFFSET(PRED_PTR(bp)) ? (heap_base + GET_OFFSET(PRED_PTR(bp))) : NULL)
#define SUCC(bp)       (GET_OFFSET(SUCC_PTR(bp)) ? (heap_base + GET_OFFSET(SUCC_PTR(bp))) : NULL)

#define SET_PRED(bp, val) (PUT_OFFSET(PRED_PTR(bp), (val) ? ((char *)(val) - heap_base) : 0))
#define SET_SUCC(bp, val) (PUT_OFFSET(SUCC_PTR(bp), (val) ? ((char *)(val) - heap_base) : 0))

static char *heap_base = 0;
static char *heap_listp = 0;
static unsigned int *seg_lists;

static void *extend_heap(size_t words);
static void *coalesce(void *bp);
static void place(void *bp, size_t asize);
static void insert_node(void *bp, size_t size);
static void delete_node(void *bp);

static int get_list_index(size_t size) {
    if (size <= 16) return 0;
    if (size <= 24) return 1;
    if (size <= 32) return 2;
    if (size <= 48) return 3;
    if (size <= 64) return 4;
    if (size <= 128) return 5;
    if (size <= 256) return 6;
    if (size <= 512) return 7;
    if (size <= 1024) return 8;
    if (size <= 2048) return 9;
    if (size <= 4096) return 10;
    if (size <= 8192) return 11;
    if (size <= 16384) return 12;
    if (size <= 32768) return 13;
    return 14;
}

int mm_init(void) {
    if ((heap_base = mem_sbrk((LIST_COUNT + 4) * WSIZE)) == (void *)-1)
        return -1;
    
    seg_lists = (unsigned int *)heap_base;
    for (int i = 0; i < LIST_COUNT; i++) {
        seg_lists[i] = 0;
    }
    
    char *start = heap_base + LIST_COUNT * WSIZE;
    PUT(start, 0);
    PUT(start + (1*WSIZE), PACK(DSIZE, 1));
    PUT(start + (2*WSIZE), PACK(DSIZE, 1));
    PUT(start + (3*WSIZE), PACK(0, 1));
    heap_listp = start + (2*WSIZE);

    if (extend_heap(CHUNKSIZE/WSIZE) == NULL)
        return -1;
    return 0;
}

static void insert_node(void *bp, size_t size) {
    int idx = get_list_index(size);
    void *search_ptr = seg_lists[idx] ? (heap_base + seg_lists[idx]) : NULL;
    void *insert_ptr = NULL;

    while (search_ptr != NULL && size > GET_SIZE(HDRP(search_ptr))) {
        insert_ptr = search_ptr;
        search_ptr = SUCC(search_ptr);
    }

    if (search_ptr != NULL) {
        if (insert_ptr != NULL) {
            SET_SUCC(bp, search_ptr);
            SET_PRED(bp, insert_ptr);
            SET_PRED(search_ptr, bp);
            SET_SUCC(insert_ptr, bp);
        } else {
            SET_SUCC(bp, search_ptr);
            SET_PRED(bp, NULL);
            SET_PRED(search_ptr, bp);
            seg_lists[idx] = (char *)bp - heap_base;
        }
    } else {
        if (insert_ptr != NULL) {
            SET_SUCC(bp, NULL);
            SET_PRED(bp, insert_ptr);
            SET_SUCC(insert_ptr, bp);
        } else {
            SET_SUCC(bp, NULL);
            SET_PRED(bp, NULL);
            seg_lists[idx] = (char *)bp - heap_base;
        }
    }
}

static void delete_node(void *bp) {
    size_t size = GET_SIZE(HDRP(bp));
    int idx = get_list_index(size);
    void *pred = PRED(bp);
    void *succ = SUCC(bp);

    if (pred != NULL) {
        if (succ != NULL) {
            SET_SUCC(pred, succ);
            SET_PRED(succ, pred);
        } else {
            SET_SUCC(pred, NULL);
        }
    } else {
        if (succ != NULL) {
            SET_PRED(succ, NULL);
            seg_lists[idx] = (char *)succ - heap_base;
        } else {
            seg_lists[idx] = 0;
        }
    }
}

static void *extend_heap(size_t words) {
    char *bp;
    size_t size;

    size = (words % 2) ? (words+1) * WSIZE : words * WSIZE;
    if ((long)(bp = mem_sbrk(size)) == -1)
        return NULL;

    PUT(HDRP(bp), PACK(size, 0));
    PUT(FTRP(bp), PACK(size, 0));
    PUT(HDRP(NEXT_BLKP(bp)), PACK(0, 1));

    return coalesce(bp);
}

static void *coalesce(void *bp) {
    size_t prev_alloc = GET_ALLOC(FTRP(PREV_BLKP(bp)));
    size_t next_alloc = GET_ALLOC(HDRP(NEXT_BLKP(bp)));
    size_t size = GET_SIZE(HDRP(bp));

    if (prev_alloc && next_alloc) {
        insert_node(bp, size);
        return bp;
    }
    else if (prev_alloc && !next_alloc) {
        delete_node(NEXT_BLKP(bp));
        size += GET_SIZE(HDRP(NEXT_BLKP(bp)));
        PUT(HDRP(bp), PACK(size, 0));
        PUT(FTRP(bp), PACK(size,0));
    }
    else if (!prev_alloc && next_alloc) {
        delete_node(PREV_BLKP(bp));
        size += GET_SIZE(HDRP(PREV_BLKP(bp)));
        PUT(FTRP(bp), PACK(size, 0));
        PUT(HDRP(PREV_BLKP(bp)), PACK(size, 0));
        bp = PREV_BLKP(bp);
    }
    else {
        delete_node(PREV_BLKP(bp));
        delete_node(NEXT_BLKP(bp));
        size += GET_SIZE(HDRP(PREV_BLKP(bp))) + GET_SIZE(FTRP(NEXT_BLKP(bp)));
        PUT(HDRP(PREV_BLKP(bp)), PACK(size, 0));
        PUT(FTRP(NEXT_BLKP(bp)), PACK(size, 0));
        bp = PREV_BLKP(bp);
    }
    insert_node(bp, size);
    return bp;
}

void *malloc(size_t size) {
    size_t asize;
    size_t extendsize;
    char *bp = NULL;

    if (heap_listp == 0) {
        mm_init();
    }
    if (size == 0)
        return NULL;

    if (size <= DSIZE)
        asize = 2*DSIZE;
    else
        asize = DSIZE * ((size + (DSIZE) + (DSIZE-1)) / DSIZE);

    int idx = get_list_index(asize);
    void *search_ptr;
    for (int i = idx; i < LIST_COUNT; i++) {
        search_ptr = seg_lists[i] ? (heap_base + seg_lists[i]) : NULL;
        while (search_ptr != NULL && asize > GET_SIZE(HDRP(search_ptr))) {
            search_ptr = SUCC(search_ptr);
        }
        if (search_ptr != NULL) {
            bp = search_ptr;
            break;
        }
    }

    if (bp != NULL) {
        place(bp, asize);
        return bp;
    }

    extendsize = MAX(asize,CHUNKSIZE);
    if ((bp = extend_heap(extendsize/WSIZE)) == NULL)
        return NULL;
    place(bp, asize);
    return bp;
}

static void place(void *bp, size_t asize) {
    size_t csize = GET_SIZE(HDRP(bp));

    delete_node(bp);

    if ((csize - asize) >= (2*DSIZE)) {
        PUT(HDRP(bp), PACK(asize, 1));
        PUT(FTRP(bp), PACK(asize, 1));
        bp = NEXT_BLKP(bp);
        PUT(HDRP(bp), PACK(csize-asize, 0));
        PUT(FTRP(bp), PACK(csize-asize, 0));
        insert_node(bp, csize-asize);
    }
    else {
        PUT(HDRP(bp), PACK(csize, 1));
        PUT(FTRP(bp), PACK(csize, 1));
    }
}

void free(void *bp) {
    if (bp == 0)
        return;

    size_t size = GET_SIZE(HDRP(bp));
    if (heap_listp == 0) {
        mm_init();
    }

    PUT(HDRP(bp), PACK(size, 0));
    PUT(FTRP(bp), PACK(size, 0));
    coalesce(bp);
}

void *realloc(void *ptr, size_t size) {
    size_t oldsize;
    void *newptr;

    if(size == 0) {
        free(ptr);
        return 0;
    }

    if(ptr == NULL) {
        return malloc(size);
    }

    newptr = malloc(size);

    if(!newptr) {
        return 0;
    }

    oldsize = GET_SIZE(HDRP(ptr));
    if(size < oldsize) oldsize = size;
    memcpy(newptr, ptr, oldsize);

    free(ptr);

    return newptr;
}

void *calloc (size_t nmemb, size_t size) {
    size_t bytes = nmemb * size;
    void *newptr;

    newptr = malloc(bytes);
    memset(newptr, 0, bytes);

    return newptr;
}

void mm_checkheap(int verbose) {
    verbose = verbose;
}
