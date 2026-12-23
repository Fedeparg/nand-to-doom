/* Pointer chasing: linked lists, a binary tree, a chained hash table. */
#include <stdio.h>
#include <stdlib.h>

struct node {
    struct node *next;
    int key, val;
};

struct tree {
    struct tree *l, *r;
    int key, count;
};

static struct node pool[4000];
static struct tree nodes[4000];
static int npool, nnodes;
static struct node *buckets[257];
static unsigned seed = 1;

static int rnd(int n)
{
    seed = seed * 1103515245u + 12345u;
    return (int)((seed >> 16) % (unsigned)n);
}

static struct node *lookup(int key, int create)
{
    struct node **b = &buckets[(unsigned)key * 2654435761u % 257], *n;

    for (n = *b; n; n = n->next)
        if (n->key == key)
            return n;
    if (!create)
        return NULL;
    n = &pool[npool++];
    n->key = key;
    n->val = 0;
    n->next = *b;
    *b = n;
    return n;
}

static void insert(struct tree **t, int key)
{
    while (*t) {
        if (key == (*t)->key) {
            (*t)->count++;
            return;
        }
        t = key < (*t)->key ? &(*t)->l : &(*t)->r;
    }
    *t = &nodes[nnodes++];
    (*t)->key = key;
    (*t)->count = 1;
}

static int walk(const struct tree *t, int depth)
{
    if (!t)
        return 0;
    return walk(t->l, depth + 1) + t->key * t->count + depth + walk(t->r, depth + 1);
}

static struct node *reverse(struct node *l)
{
    struct node *r = NULL, *n;

    for (; l; l = n) {
        n = l->next;
        l->next = r;
        r = l;
    }
    return r;
}

int main(void)
{
    struct tree *root = NULL;
    int i, k, sum = 0, miss = 0;

    for (i = 0; i < 12000; i++)
        lookup(rnd(3000), 1)->val += i;
    for (i = 0; i < 12000; i++) {
        struct node *n = lookup(rnd(6000), 0);
        if (n)
            sum += n->val;
        else
            miss++;
    }
    printf("hash %d %d %d\n", npool, sum, miss);
    for (i = 0; i < 8000; i++)
        insert(&root, rnd(3500));
    for (k = 0; k < 5; k++)
        printf("tree %d %d\n", nnodes, walk(root, 0));
    for (k = 0; k < 40; k++) {
        const struct node *n;
        unsigned s = 0;
        for (i = 0; i < 257; i++) {
            buckets[i] = reverse(buckets[i]);
            for (n = buckets[i]; n; n = n->next)
                s = s * 3 + (unsigned)n->key;
        }
        sum ^= (int)s;
    }
    printf("lists %d\n", sum);
    return 0;
}
