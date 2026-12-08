#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DEFAULT_CSV "dataset_id_ascending(100 sampled).csv"
#define LINE_SIZE 1024
#define MAX_SCORE 100
#define MID_DIGITS 4
#define FOLD_DIGITS 3
#define FOLD_DIGITS_SMALL 2
#define HASH_M 101
#define HASH_S 2
#define ROUNDS 5
#define SEARCH_REPEAT 2000000
#define ALL_KEYS_REPEAT 20000
#define GRID_COLUMNS 20
#define PATTERN_KEYS 100
#define PATTERN_BASE 100000
#define RANDOM_TRIALS 10000
#define SAMPLE_TRIALS 3000

#ifndef SEED
#define SEED 20261208ULL
#endif

typedef struct {
    int id;
    char *name;
    char gender;
    int korean;
    int english;
    int math;
    int total;
} Student;

typedef struct {
    Student *items;
    int count;
    int capacity;
} StudentList;

typedef enum {
    HASH_DIVISION,
    HASH_MID_SQUARE,
    HASH_FOLDING,
    HASH_FOLDING_SMALL
} HashMethod;

typedef struct {
    int m;
    int s;
    int capacity;
    HashMethod method;
    int *slots;
} HashTable;

typedef struct {
    long long collisions;
    long long total_probes;
    int max_probe;
    int overflows;
    int *bucket_keys;
} InsertStats;

typedef struct {
    int m;
    int s;
} TableShape;

static const TableShape prime_shapes[] = {{199, 1}, {101, 2}, {53, 4}, {41, 5}};
static const TableShape plain_shapes[] = {{200, 1}, {100, 2}, {52, 4}, {40, 5}};
static const int pattern_strides[] = {1, 2, 5, 10, 20, 25};

typedef struct {
    double mean_collisions;
    double sd_collisions;
    double mean_max_probe;
    double mean_empty;
} RandomBaseline;

static unsigned long long rng_state = SEED;
static unsigned long long sim_state = SEED ^ 0xA5A5A5A5A5A5A5A5ULL;
static unsigned long long sample_state = SEED ^ 0x5A5A5A5A5A5A5A5AULL;
static volatile long long sink;

static unsigned long long next_random_from(unsigned long long *state)
{
    unsigned long long z;

    *state += 0x9E3779B97F4A7C15ULL;
    z = *state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

static unsigned long long next_random(void)
{
    unsigned long long z;

    rng_state += 0x9E3779B97F4A7C15ULL;
    z = rng_state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

static int random_below(int bound)
{
    return (int)(next_random() % (unsigned long long)bound);
}

static void *checked_malloc(size_t size)
{
    void *memory = malloc(size == 0 ? 1 : size);

    if (memory == NULL)
    {
        fprintf(stderr, "Memory allocation failed.\n");
        exit(EXIT_FAILURE);
    }
    return memory;
}

static char *copy_text(const char *text)
{
    size_t length = strlen(text);
    char *copy = (char *)checked_malloc(length + 1);

    memcpy(copy, text, length + 1);
    return copy;
}

static void strip_line_end(char *line)
{
    size_t length = strlen(line);

    while (length > 0 && (line[length - 1] == '\n' || line[length - 1] == '\r'))
        line[--length] = '\0';
}

static int split_fields(char *line, char **fields, int max_fields)
{
    int count = 0;
    char *p = line;

    fields[count++] = p;
    while (*p != '\0')
    {
        if (*p == ',')
        {
            *p = '\0';
            if (count == max_fields)
                return -1;
            fields[count++] = p + 1;
        }
        p++;
    }
    return count;
}

static int valid_score(int score)
{
    return score >= 0 && score <= MAX_SCORE;
}

static void add_student(StudentList *list, const Student *s)
{
    if (list->count == list->capacity)
    {
        Student *bigger;

        list->capacity = list->capacity == 0 ? 128 : list->capacity * 2;
        bigger = (Student *)realloc(list->items, (size_t)list->capacity * sizeof(Student));
        if (bigger == NULL)
        {
            fprintf(stderr, "Memory allocation failed.\n");
            exit(EXIT_FAILURE);
        }
        list->items = bigger;
    }
    list->items[list->count++] = *s;
}

static int load_students(const char *path, StudentList *list)
{
    FILE *file = fopen(path, "r");
    char line[LINE_SIZE];
    int line_number = 0;
    int i;

    if (file == NULL)
        return 0;

    list->items = NULL;
    list->count = 0;
    list->capacity = 0;

    while (fgets(line, sizeof(line), file) != NULL)
    {
        char *fields[6];
        char *start = line;
        Student s;

        line_number++;
        strip_line_end(line);
        if (line_number == 1)
        {
            if ((unsigned char)start[0] == 0xEF && (unsigned char)start[1] == 0xBB &&
                (unsigned char)start[2] == 0xBF)
                start += 3;
            if (strncmp(start, "ID,", 3) == 0)
                continue;
        }
        if (*start == '\0')
            continue;
        if (split_fields(start, fields, 6) != 6)
        {
            fprintf(stderr, "Invalid CSV line %d\n", line_number);
            fclose(file);
            exit(EXIT_FAILURE);
        }

        s.id = atoi(fields[0]);
        s.name = copy_text(fields[1]);
        s.gender = fields[2][0];
        s.korean = atoi(fields[3]);
        s.english = atoi(fields[4]);
        s.math = atoi(fields[5]);
        if (s.id <= 0 || !valid_score(s.korean) || !valid_score(s.english) ||
            !valid_score(s.math))
        {
            fprintf(stderr, "Invalid data on line %d\n", line_number);
            fclose(file);
            exit(EXIT_FAILURE);
        }
        s.total = s.korean + s.english + s.math;
        add_student(list, &s);
    }
    fclose(file);

    for (i = 0; i < list->count; i++)
    {
        int j;

        for (j = i + 1; j < list->count; j++)
        {
            if (list->items[i].id == list->items[j].id)
            {
                fprintf(stderr, "Duplicate ID %d\n", list->items[i].id);
                exit(EXIT_FAILURE);
            }
        }
    }
    return 1;
}

static unsigned long long power_of_ten(int exponent)
{
    unsigned long long value = 1;

    while (exponent-- > 0)
        value *= 10;
    return value;
}

static int digit_count(unsigned long long value)
{
    int digits = 1;

    while (value >= 10)
    {
        value /= 10;
        digits++;
    }
    return digits;
}

static int hash_division(int id, int m)
{
    return id % m;
}

static unsigned long long mid_square_digits(int id)
{
    unsigned long long square = (unsigned long long)id * (unsigned long long)id;
    int digits = digit_count(square);
    int drop = digits > MID_DIGITS ? (digits - MID_DIGITS) / 2 : 0;

    return (square / power_of_ten(drop)) % power_of_ten(MID_DIGITS);
}

static int hash_mid_square(int id, int m)
{
    return (int)(mid_square_digits(id) % (unsigned long long)m);
}

static unsigned long long folding_sum(int id, int piece_digits)
{
    unsigned long long piece = power_of_ten(piece_digits);
    unsigned long long value = (unsigned long long)id;
    unsigned long long sum = 0;

    while (value > 0)
    {
        sum += value % piece;
        value /= piece;
    }
    return sum;
}

static int hash_folding(int id, int m, int piece_digits)
{
    return (int)(folding_sum(id, piece_digits) % (unsigned long long)m);
}

static int hash_key(HashMethod method, int id, int m)
{
    if (method == HASH_DIVISION)
        return hash_division(id, m);
    if (method == HASH_MID_SQUARE)
        return hash_mid_square(id, m);
    if (method == HASH_FOLDING)
        return hash_folding(id, m, FOLD_DIGITS);
    return hash_folding(id, m, FOLD_DIGITS_SMALL);
}

static const char *method_name(HashMethod method)
{
    if (method == HASH_DIVISION)
        return "Division";
    if (method == HASH_MID_SQUARE)
        return "Mid-Square";
    if (method == HASH_FOLDING)
        return "Folding";
    return "Folding(2-digit)";
}

static void table_init(HashTable *t, int m, int s, HashMethod method)
{
    int i;

    t->m = m;
    t->s = s;
    t->capacity = m * s;
    t->method = method;
    t->slots = (int *)checked_malloc((size_t)t->capacity * sizeof(int));
    for (i = 0; i < t->capacity; i++)
        t->slots[i] = -1;
}

static void table_free(HashTable *t)
{
    free(t->slots);
    t->slots = NULL;
}

static void table_insert(HashTable *t, const int *keys, int key_index, InsertStats *st)
{
    int bucket = hash_key(t->method, keys[key_index], t->m);
    int pos = bucket * t->s;
    int probes = 0;

    st->bucket_keys[bucket]++;
    while (probes < t->capacity)
    {
        probes++;
        if (t->slots[pos] == -1)
        {
            t->slots[pos] = key_index;
            break;
        }
        st->collisions++;
        pos = (pos + 1) % t->capacity;
    }
    if (probes == t->capacity && t->slots[pos] != key_index)
    {
        fprintf(stderr, "Hash table is full.\n");
        exit(EXIT_FAILURE);
    }

    st->total_probes += probes;
    if (probes > st->max_probe)
        st->max_probe = probes;
    if (pos / t->s != bucket)
        st->overflows++;
}

static void build_table(HashTable *t, int m, int s, HashMethod method,
                        const int *keys, int n, InsertStats *st)
{
    int i;

    if (n > m * s)
    {
        fprintf(stderr, "Too many keys (%d) for capacity %d\n", n, m * s);
        exit(EXIT_FAILURE);
    }
    table_init(t, m, s, method);
    st->collisions = 0;
    st->total_probes = 0;
    st->max_probe = 0;
    st->overflows = 0;
    st->bucket_keys = (int *)checked_malloc((size_t)m * sizeof(int));
    for (i = 0; i < m; i++)
        st->bucket_keys[i] = 0;
    for (i = 0; i < n; i++)
        table_insert(t, keys, i, st);
}

static int hash_search(const HashTable *t, const int *keys, int id, int *probes)
{
    int pos = hash_key(t->method, id, t->m) * t->s;
    int i;

    *probes = 0;
    for (i = 0; i < t->capacity; i++)
    {
        int k = t->slots[pos];

        (*probes)++;
        if (k == -1)
            return -1;
        if (keys[k] == id)
            return k;
        pos = (pos + 1) % t->capacity;
    }
    return -1;
}

static int binary_search(const int *sorted_ids, int n, int id, int *comparisons)
{
    int low = 0;
    int high = n - 1;

    *comparisons = 0;
    while (low <= high)
    {
        int mid = low + (high - low) / 2;

        (*comparisons)++;
        if (sorted_ids[mid] == id)
            return mid;
        (*comparisons)++;
        if (sorted_ids[mid] < id)
            low = mid + 1;
        else
            high = mid - 1;
    }
    return -1;
}

static double square_root(double value)
{
    double x = value > 1.0 ? value : 1.0;
    int i;

    if (value <= 0.0)
        return 0.0;
    for (i = 0; i < 60; i++)
        x = 0.5 * (x + value / x);
    return x;
}

static RandomBaseline simulate_random(int m, int s, int n)
{
    RandomBaseline b = {0.0, 0.0, 0.0, 0.0};
    int capacity = m * s;
    int *slots = (int *)checked_malloc((size_t)capacity * sizeof(int));
    int *used = (int *)checked_malloc((size_t)m * sizeof(int));
    double sum = 0.0;
    double sum_sq = 0.0;
    int trial;

    for (trial = 0; trial < RANDOM_TRIALS; trial++)
    {
        long long collisions = 0;
        int max_probe = 0;
        int empty = m;
        int i;

        for (i = 0; i < capacity; i++)
            slots[i] = 0;
        for (i = 0; i < m; i++)
            used[i] = 0;
        for (i = 0; i < n; i++)
        {
            int bucket = (int)(next_random_from(&sim_state) % (unsigned long long)m);
            int pos = bucket * s;
            int probes = 1;

            if (used[bucket]++ == 0)
                empty--;
            while (slots[pos])
            {
                collisions++;
                probes++;
                pos = (pos + 1) % capacity;
            }
            slots[pos] = 1;
            if (probes > max_probe)
                max_probe = probes;
        }
        sum += (double)collisions;
        sum_sq += (double)collisions * (double)collisions;
        b.mean_max_probe += max_probe;
        b.mean_empty += empty;
    }

    b.mean_collisions = sum / RANDOM_TRIALS;
    b.sd_collisions = square_root(sum_sq / RANDOM_TRIALS - b.mean_collisions * b.mean_collisions);
    b.mean_max_probe /= RANDOM_TRIALS;
    b.mean_empty /= RANDOM_TRIALS;
    free(slots);
    free(used);
    return b;
}

static int longest_cluster(const HashTable *t)
{
    int best = 0;
    int run = 0;
    int i;

    for (i = 0; i < 2 * t->capacity; i++)
    {
        if (t->slots[i % t->capacity] != -1)
        {
            run++;
            if (run > best)
                best = run;
        }
        else
            run = 0;
    }
    return best > t->capacity ? t->capacity : best;
}

static int is_prime(int value)
{
    int d;

    if (value < 2)
        return 0;
    for (d = 2; d * d <= value; d++)
    {
        if (value % d == 0)
            return 0;
    }
    return 1;
}

static int used_buckets(const int *bucket_keys, int m)
{
    int used = 0;
    int i;

    for (i = 0; i < m; i++)
    {
        if (bucket_keys[i] > 0)
            used++;
    }
    return used;
}

static void print_shape_row(int m, int s, const int *keys, int n)
{
    HashTable t;
    InsertStats st;

    build_table(&t, m, s, HASH_DIVISION, keys, n, &st);
    printf("%-5d %-5d %8d %14lld %10d %10d %12d   %s\n", m, s, m * s, st.collisions,
           st.overflows, st.max_probe, used_buckets(st.bucket_keys, m),
           is_prime(m) ? "prime" : "not prime");
    free(st.bucket_keys);
    table_free(&t);
}

static void run_experiment1(const int *keys, int n)
{
    int pairs = (int)(sizeof(prime_shapes) / sizeof(prime_shapes[0]));
    int strides = (int)(sizeof(pattern_strides) / sizeof(pattern_strides[0]));
    int pattern[PATTERN_KEYS];
    int p;
    int i;

    printf("[Experiment 1] Prime vs Non-Prime\n\n");
    printf("Hash : H(id) = id mod m, %d keys inserted in CSV order\n\n", n);
    printf("%-5s %-5s %8s %14s %10s %10s %12s\n", "m", "s", "Capacity", "Collisions",
           "Overflows", "Max Probe", "Used Buckets");
    printf("-------------------------------------------------------------------------------\n");
    for (p = 0; p < pairs; p++)
    {
        print_shape_row(prime_shapes[p].m, prime_shapes[p].s, keys, n);
        print_shape_row(plain_shapes[p].m, plain_shapes[p].s, keys, n);
        if (p + 1 < pairs)
            printf("\n");
    }

    printf("\nIdeal random hashing (%d simulated insert orders of %d keys)\n\n", RANDOM_TRIALS, n);
    printf("%-5s %-5s %8s %22s %16s\n", "m", "s", "Capacity", "Collisions (mean +- sd)",
           "Max Probe (mean)");
    printf("---------------------------------------------------------------\n");
    for (p = 0; p < pairs; p++)
    {
        RandomBaseline b1 = simulate_random(prime_shapes[p].m, prime_shapes[p].s, n);
        RandomBaseline b2 = simulate_random(plain_shapes[p].m, plain_shapes[p].s, n);

        printf("%-5d %-5d %8d %14.1f +- %5.1f %16.2f\n", prime_shapes[p].m, prime_shapes[p].s,
               prime_shapes[p].m * prime_shapes[p].s, b1.mean_collisions, b1.sd_collisions,
               b1.mean_max_probe);
        printf("%-5d %-5d %8d %14.1f +- %5.1f %16.2f\n", plain_shapes[p].m, plain_shapes[p].s,
               plain_shapes[p].m * plain_shapes[p].s, b2.mean_collisions, b2.sd_collisions,
               b2.mean_max_probe);
    }

    printf("\nReference : %d patterned keys %d + stride x i (i = 1..%d), s = %d\n\n",
           PATTERN_KEYS, PATTERN_BASE, PATTERN_KEYS, HASH_S);
    printf("%-8s %22s %22s\n", "Stride", "m = 101 (prime)", "m = 100 (not prime)");
    printf("%-8s %11s %10s %11s %10s\n", "", "Collisions", "Buckets", "Collisions", "Buckets");
    printf("--------------------------------------------------------\n");
    for (p = 0; p < strides; p++)
    {
        HashTable t1;
        HashTable t2;
        InsertStats s1;
        InsertStats s2;

        for (i = 0; i < PATTERN_KEYS; i++)
            pattern[i] = PATTERN_BASE + pattern_strides[p] * (i + 1);
        build_table(&t1, 101, HASH_S, HASH_DIVISION, pattern, PATTERN_KEYS, &s1);
        build_table(&t2, 100, HASH_S, HASH_DIVISION, pattern, PATTERN_KEYS, &s2);
        printf("%-8d %11lld %10d %11lld %10d\n", pattern_strides[p], s1.collisions,
               used_buckets(s1.bucket_keys, 101), s2.collisions,
               used_buckets(s2.bucket_keys, 100));
        free(s1.bucket_keys);
        free(s2.bucket_keys);
        table_free(&t1);
        table_free(&t2);
    }
    printf("\n");
}

static void print_distribution_summary(const int *bucket_keys, int m, int n)
{
    int histogram[6] = {0, 0, 0, 0, 0, 0};
    int max_keys = 0;
    double mean = (double)n / m;
    double variance = 0.0;
    int i;

    for (i = 0; i < m; i++)
    {
        int k = bucket_keys[i];

        histogram[k >= 5 ? 5 : k]++;
        if (k > max_keys)
            max_keys = k;
        variance += (k - mean) * (k - mean);
    }
    variance /= m;
    printf("%5d %5d %5d %5d %5d %5d %9d %10.3f\n", histogram[0], histogram[1], histogram[2],
           histogram[3], histogram[4], histogram[5], max_keys, variance);
}

static void print_bucket_grid(const char *name, const int *bucket_keys, int m)
{
    int i;

    printf("%s : keys per bucket (row = %d buckets)\n", name, GRID_COLUMNS);
    for (i = 0; i < m; i++)
    {
        if (i % GRID_COLUMNS == 0)
            printf("  %3d-%3d |", i, i + GRID_COLUMNS - 1 < m - 1 ? i + GRID_COLUMNS - 1 : m - 1);
        printf(" %d", bucket_keys[i]);
        if (i % GRID_COLUMNS == GRID_COLUMNS - 1 || i == m - 1)
            printf("\n");
    }
    printf("\n");
}

static void run_experiment2(const int *keys, int n)
{
    HashMethod methods[] = {HASH_DIVISION, HASH_MID_SQUARE, HASH_FOLDING, HASH_FOLDING_SMALL};
    int method_count = (int)(sizeof(methods) / sizeof(methods[0]));
    InsertStats stats[4];
    HashTable tables[4];
    int k;

    for (k = 0; k < method_count; k++)
        build_table(&tables[k], HASH_M, HASH_S, methods[k], keys, n, &stats[k]);

    printf("[Experiment 2] Hash Functions\n\n");
    printf("m = %d, s = %d, Capacity = %d, %d keys inserted in CSV order\n",
           HASH_M, HASH_S, HASH_M * HASH_S, n);
    printf("Mid-Square : middle %d digits of id^2, then mod m\n", MID_DIGITS);
    printf("Folding    : id split into %d-digit pieces from the right, pieces summed, then mod m\n\n",
           FOLD_DIGITS);
    printf("%-17s %10s %17s %10s %10s %16s\n", "Method", "Collisions", "Max Probe Length",
           "Overflows", "Avg Probe", "Longest Cluster");
    printf("--------------------------------------------------------------------------------------\n");
    for (k = 0; k < method_count; k++)
    {
        if (methods[k] == HASH_FOLDING_SMALL)
            printf("(reference)\n");
        printf("%-17s %10lld %17d %10d %10.2f %16d\n", method_name(methods[k]),
               stats[k].collisions, stats[k].max_probe, stats[k].overflows,
               (double)stats[k].total_probes / n, longest_cluster(&tables[k]));
    }

    {
        RandomBaseline b = simulate_random(HASH_M, HASH_S, n);

        printf("%-17s %10.1f %17.2f %10s %10s %16s   (mean of %d random trials, sd %.1f)\n",
               "Random(ideal)", b.mean_collisions, b.mean_max_probe, "-", "-", "-", RANDOM_TRIALS,
               b.sd_collisions);
        printf("\nBucket Key Distribution (number of buckets holding k keys, ideal mean = %.2f)\n\n",
               (double)n / HASH_M);
        printf("Ideal random hashing : about %.1f empty buckets, variance about %.2f\n\n",
               b.mean_empty, (double)n / HASH_M * (1.0 - 1.0 / HASH_M));
    }
    printf("%-17s %5s %5s %5s %5s %5s %5s %9s %10s\n", "Method", "k=0", "k=1", "k=2", "k=3",
           "k=4", "k>=5", "Max Keys", "Variance");
    printf("-------------------------------------------------------------------------------\n");
    for (k = 0; k < method_count; k++)
    {
        printf("%-17s ", method_name(methods[k]));
        print_distribution_summary(stats[k].bucket_keys, HASH_M, n);
    }
    printf("\n");

    for (k = 0; k < method_count; k++)
        print_bucket_grid(method_name(methods[k]), stats[k].bucket_keys, HASH_M);

    {
        int pattern[PATTERN_KEYS];
        int set;

        printf("Reference : patterned IDs, m = %d, s = %d (Collisions / Max Probe)\n\n",
               HASH_M, HASH_S);
        printf("%-30s", "Key Set");
        for (k = 0; k < method_count; k++)
            printf(" %16s", method_name(methods[k]));
        printf("\n");
        printf("------------------------------------------------------------------------------------------------\n");
        for (set = 0; set < 3; set++)
        {
            int stride = set == 0 ? 1 : (set == 1 ? 10 : 101);
            const char *label = set == 0 ? "Consecutive (100001..100100)" :
                                (set == 1 ? "Stride 10 (100010..101000)" :
                                            "Stride 101 (100101..110100)");
            int i;

            for (i = 0; i < PATTERN_KEYS; i++)
                pattern[i] = PATTERN_BASE + stride * (i + 1);
            printf("%-30s", label);
            for (k = 0; k < method_count; k++)
            {
                HashTable t;
                InsertStats ps;

                build_table(&t, HASH_M, HASH_S, methods[k], pattern, PATTERN_KEYS, &ps);
                printf(" %10lld / %3d", ps.collisions, ps.max_probe);
                free(ps.bucket_keys);
                table_free(&t);
            }
            printf("\n");
        }
        printf("\n");
    }

    for (k = 0; k < method_count; k++)
    {
        free(stats[k].bucket_keys);
        table_free(&tables[k]);
    }
}

static void run_sampling_check(const int *keys, int n, const char *full_path)
{
    HashMethod methods[] = {HASH_DIVISION, HASH_MID_SQUARE, HASH_FOLDING, HASH_FOLDING_SMALL};
    int method_count = (int)(sizeof(methods) / sizeof(methods[0]));
    StudentList full;
    long long observed[4];
    double sum[4] = {0.0, 0.0, 0.0, 0.0};
    double sum_sq[4] = {0.0, 0.0, 0.0, 0.0};
    int at_least[4] = {0, 0, 0, 0};
    int *index;
    int *sample;
    int trial;
    int k;
    int i;

    if (!load_students(full_path, &full) || full.count < n)
    {
        fprintf(stderr, "Cannot use full data for sampling check: %s\n", full_path);
        return;
    }

    for (k = 0; k < method_count; k++)
    {
        HashTable t;
        InsertStats st;

        build_table(&t, HASH_M, HASH_S, methods[k], keys, n, &st);
        observed[k] = st.collisions;
        free(st.bucket_keys);
        table_free(&t);
    }

    index = (int *)checked_malloc((size_t)full.count * sizeof(int));
    sample = (int *)checked_malloc((size_t)n * sizeof(int));
    for (i = 0; i < full.count; i++)
        index[i] = i;

    for (trial = 0; trial < SAMPLE_TRIALS; trial++)
    {
        for (i = 0; i < n; i++)
        {
            int j = i + (int)(next_random_from(&sample_state) % (unsigned long long)(full.count - i));
            int temp = index[i];
            int value;
            int p;

            index[i] = index[j];
            index[j] = temp;
            value = full.items[index[i]].id;
            p = i;
            while (p > 0 && sample[p - 1] > value)
            {
                sample[p] = sample[p - 1];
                p--;
            }
            sample[p] = value;
        }
        for (k = 0; k < method_count; k++)
        {
            HashTable t;
            InsertStats st;

            build_table(&t, HASH_M, HASH_S, methods[k], sample, n, &st);
            sum[k] += (double)st.collisions;
            sum_sq[k] += (double)st.collisions * (double)st.collisions;
            if (st.collisions >= observed[k])
                at_least[k]++;
            free(st.bucket_keys);
            table_free(&t);
        }
    }

    printf("Sampling check : %d random samples of %d IDs from %s (%d students),\n",
           SAMPLE_TRIALS, n, full_path, full.count);
    printf("                 each inserted in ascending ID order like the given file\n\n");
    printf("%-17s %12s %18s %16s\n", "Method", "This Data", "Samples mean +- sd", "Samples >= This");
    printf("------------------------------------------------------------------\n");
    for (k = 0; k < method_count; k++)
    {
        double mean = sum[k] / SAMPLE_TRIALS;
        double sd = square_root(sum_sq[k] / SAMPLE_TRIALS - mean * mean);

        printf("%-17s %12lld %10.1f +- %5.1f %15.1f%%\n", method_name(methods[k]), observed[k],
               mean, sd, 100.0 * at_least[k] / SAMPLE_TRIALS);
    }
    printf("\nBucket load over all %d IDs of the full data (ideal %.1f per bucket)\n\n",
           full.count, (double)full.count / HASH_M);
    printf("%-17s %10s %10s %14s\n", "Method", "Min Keys", "Max Keys", "Max / Ideal");
    printf("------------------------------------------------------\n");
    for (k = 0; k < method_count; k++)
    {
        int *load = (int *)checked_malloc((size_t)HASH_M * sizeof(int));
        int min_load;
        int max_load;

        for (i = 0; i < HASH_M; i++)
            load[i] = 0;
        for (i = 0; i < full.count; i++)
            load[hash_key(methods[k], full.items[i].id, HASH_M)]++;
        min_load = load[0];
        max_load = load[0];
        for (i = 1; i < HASH_M; i++)
        {
            if (load[i] < min_load)
                min_load = load[i];
            if (load[i] > max_load)
                max_load = load[i];
        }
        printf("%-17s %10d %10d %14.2f\n", method_name(methods[k]), min_load, max_load,
               max_load / ((double)full.count / HASH_M));
        free(load);
    }
    printf("\n");

    free(index);
    free(sample);
    for (i = 0; i < full.count; i++)
        free(full.items[i].name);
    free(full.items);
}

static void print_student(const char *label, const Student *s, int cost, const char *cost_name)
{
    printf("%-14s: ID %d, Name %s, Korean %d, English %d, Math %d, Total %d (%s %d)\n",
           label, s->id, s->name, s->korean, s->english, s->math, s->total, cost_name, cost);
}

static double time_hash(const HashTable *t, const int *keys, const int *targets, int target_count,
                        long long repeat, double *total_ms)
{
    double sum_ms = 0.0;
    int round;

    for (round = 0; round < ROUNDS; round++)
    {
        clock_t start = clock();
        clock_t end;
        long long r;

        for (r = 0; r < repeat; r++)
        {
            int k;

            for (k = 0; k < target_count; k++)
            {
                int probes;

                sink += hash_search(t, keys, targets[k], &probes);
            }
        }
        end = clock();
        sum_ms += (double)(end - start) * 1000.0 / CLOCKS_PER_SEC;
    }
    *total_ms = sum_ms / ROUNDS;
    return *total_ms * 1e6 / ((double)repeat * target_count);
}

static double time_binary(const int *sorted_ids, int n, const int *targets, int target_count,
                          long long repeat, double *total_ms)
{
    double sum_ms = 0.0;
    int round;

    for (round = 0; round < ROUNDS; round++)
    {
        clock_t start = clock();
        clock_t end;
        long long r;

        for (r = 0; r < repeat; r++)
        {
            int k;

            for (k = 0; k < target_count; k++)
            {
                int comparisons;

                sink += binary_search(sorted_ids, n, targets[k], &comparisons);
            }
        }
        end = clock();
        sum_ms += (double)(end - start) * 1000.0 / CLOCKS_PER_SEC;
    }
    *total_ms = sum_ms / ROUNDS;
    return *total_ms * 1e6 / ((double)repeat * target_count);
}

static void run_experiment3(const StudentList *list, const int *keys)
{
    int n = list->count;
    HashTable table;
    InsertStats st;
    int *sorted_ids = (int *)checked_malloc((size_t)n * sizeof(int));
    int *sorted_index = (int *)checked_malloc((size_t)n * sizeof(int));
    int target_index = random_below(n);
    int target = keys[target_index];
    int hash_probes;
    int binary_comparisons;
    int found_hash;
    int found_binary;
    double hash_total;
    double binary_total;
    double hash_avg;
    double binary_avg;
    long long hash_probe_sum = 0;
    long long binary_cmp_sum = 0;
    int i;
    int j;

    build_table(&table, HASH_M, HASH_S, HASH_DIVISION, keys, n, &st);

    for (i = 0; i < n; i++)
        sorted_index[i] = i;
    for (i = 1; i < n; i++)
    {
        int value = sorted_index[i];

        j = i;
        while (j > 0 && keys[sorted_index[j - 1]] > keys[value])
        {
            sorted_index[j] = sorted_index[j - 1];
            j--;
        }
        sorted_index[j] = value;
    }
    for (i = 0; i < n; i++)
        sorted_ids[i] = keys[sorted_index[i]];

    for (i = 0; i < n; i++)
    {
        int probes;
        int comparisons;

        if (hash_search(&table, keys, keys[i], &probes) != i ||
            binary_search(sorted_ids, n, keys[i], &comparisons) < 0)
        {
            fprintf(stderr, "Search verification failed for ID %d\n", keys[i]);
            exit(EXIT_FAILURE);
        }
        hash_probe_sum += probes;
        binary_cmp_sum += comparisons;
    }

    found_hash = hash_search(&table, keys, target, &hash_probes);
    found_binary = binary_search(sorted_ids, n, target, &binary_comparisons);

    hash_avg = time_hash(&table, keys, &target, 1, SEARCH_REPEAT, &hash_total);
    binary_avg = time_binary(sorted_ids, n, &target, 1, SEARCH_REPEAT, &binary_total);

    printf("[Experiment 3] Search Performance\n\n");
    printf("Hash table : Division, m = %d, s = %d | Binary search : %d IDs sorted ascending\n",
           HASH_M, HASH_S, n);
    printf("Target ID  : %d (chosen at random, seed = %llu)\n",
           target, (unsigned long long)SEED);
    print_student("Hash Search", &list->items[found_hash], hash_probes, "slots checked");
    print_student("Binary Search", &list->items[sorted_index[found_binary]], binary_comparisons,
                  "comparisons");
    printf("\nSearches : %d (same ID, each method, averaged over %d rounds)\n\n",
           SEARCH_REPEAT, ROUNDS);
    printf("%-16s %16s %18s\n", "Method", "Total Time(ms)", "Average Time(ns)");
    printf("------------------------------------------------------\n");
    printf("%-16s %16.3f %18.3f\n", "Hash Search", hash_total, hash_avg);
    printf("%-16s %16.3f %18.3f\n", "Binary Search", binary_total, binary_avg);

    hash_avg = time_hash(&table, keys, keys, n, ALL_KEYS_REPEAT, &hash_total);
    binary_avg = time_binary(sorted_ids, n, keys, n, ALL_KEYS_REPEAT, &binary_total);
    printf("\nReference : all %d IDs, each searched %d times (%lld searches per method)\n\n",
           n, ALL_KEYS_REPEAT, (long long)n * ALL_KEYS_REPEAT);
    printf("%-16s %16s %18s %16s\n", "Method", "Total Time(ms)", "Average Time(ns)",
           "Avg Slots/Cmp");
    printf("-----------------------------------------------------------------------\n");
    printf("%-16s %16.3f %18.3f %16.2f\n", "Hash Search", hash_total, hash_avg,
           (double)hash_probe_sum / n);
    printf("%-16s %16.3f %18.3f %16.2f\n", "Binary Search", binary_total, binary_avg,
           (double)binary_cmp_sum / n);

    free(st.bucket_keys);
    table_free(&table);
    free(sorted_ids);
    free(sorted_index);
}

int main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] : DEFAULT_CSV;
    StudentList list;
    int *keys;
    int i;

    if (!load_students(path, &list) || list.count == 0)
    {
        fprintf(stderr, "Cannot read student data: %s\n", path);
        return EXIT_FAILURE;
    }

    keys = (int *)checked_malloc((size_t)list.count * sizeof(int));
    for (i = 0; i < list.count; i++)
        keys[i] = list.items[i].id;

    printf("Students loaded : %d (%s)\n\n", list.count, path);

    run_experiment1(keys, list.count);
    run_experiment2(keys, list.count);
    if (argc > 2)
        run_sampling_check(keys, list.count, argv[2]);
    run_experiment3(&list, keys);

    free(keys);
    for (i = 0; i < list.count; i++)
        free(list.items[i].name);
    free(list.items);
    return 0;
}
