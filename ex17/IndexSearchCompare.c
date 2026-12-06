#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DEFAULT_CSV "dataset_id_ascending.csv"
#define LINE_SIZE 1024
#define MAX_SCORE 100
#define MAX_TOTAL (3 * MAX_SCORE)
#define KEY_COUNT (MAX_TOTAL + 1)
#define WEIGHTED_KEY_COUNT 1000
#define ROUNDS 5
#define SEARCH_REPEAT 2000
#define INDEX_REPEAT 200
#define BUILD_REPEAT 20000
#define REGION_WIDTH 50

#ifndef SEED
#define SEED 20261206ULL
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

typedef struct {
    int max_total;
    int start;
} IndexEntry;

typedef struct {
    unsigned long long comparisons;
    unsigned long long probes;
} Counter;

typedef struct {
    unsigned long long index_comparisons;
    unsigned long long block_comparisons;
    unsigned long long duplicate_comparisons;
} IndexCounter;

typedef int (*LowerBound)(const int *t, int n, int key, Counter *c);

static const int index_sizes[] = {
    5, 10, 20, 50, 100, 125, 150, 175, 200, 225, 250, 300, 400, 500, 1000, 2000
};

static unsigned long long rng_state = SEED;
static volatile long long sink;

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

        list->capacity = list->capacity == 0 ? 1024 : list->capacity * 2;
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
        if (!valid_score(s.korean) || !valid_score(s.english) || !valid_score(s.math))
        {
            fprintf(stderr, "Invalid score on line %d\n", line_number);
            fclose(file);
            exit(EXIT_FAILURE);
        }
        s.total = s.korean + s.english + s.math;
        add_student(list, &s);
    }

    fclose(file);
    return 1;
}

static Student *sort_by_total(const StudentList *list, int *counts, int *first)
{
    Student *sorted = (Student *)checked_malloc((size_t)list->count * sizeof(Student));
    int next[KEY_COUNT];
    int i;

    for (i = 0; i < KEY_COUNT; i++)
        counts[i] = 0;
    for (i = 0; i < list->count; i++)
        counts[list->items[i].total]++;

    first[0] = 0;
    for (i = 1; i < KEY_COUNT; i++)
        first[i] = first[i - 1] + counts[i - 1];
    for (i = 0; i < KEY_COUNT; i++)
        next[i] = first[i];

    for (i = 0; i < list->count; i++)
        sorted[next[list->items[i].total]++] = list->items[i];
    return sorted;
}

static int binary_lower_bound(const int *t, int n, int key, Counter *c)
{
    int low = 0;
    int high = n;

    while (low < high)
    {
        int mid = low + (high - low) / 2;

        c->probes++;
        c->comparisons++;
        if (t[mid] < key)
            low = mid + 1;
        else
            high = mid;
    }
    return low;
}

static int interpolation_lower_bound(const int *t, int n, int key, Counter *c)
{
    int low = 0;
    int high = n - 1;

    while (low <= high)
    {
        int pos;

        c->comparisons++;
        if (t[low] >= key)
            return low;
        c->comparisons++;
        if (t[high] < key)
            return high + 1;

        pos = low + (int)((long long)(key - t[low]) * (high - low + 1) /
                          (t[high] - t[low] + 1));
        c->probes++;
        c->comparisons++;
        if (t[pos] < key)
            low = pos + 1;
        else
            high = pos - 1;
    }
    return low;
}

static int classic_interpolation_lower_bound(const int *t, int n, int key, Counter *c)
{
    int low = 0;
    int high = n - 1;

    while (low <= high)
    {
        int pos;

        c->comparisons++;
        if (t[low] >= key)
            return low;
        c->comparisons++;
        if (t[high] < key)
            return high + 1;

        pos = low + (int)((long long)(key - t[low]) * (high - low) / (t[high] - t[low]));
        c->probes++;
        c->comparisons++;
        if (t[pos] < key)
            low = pos + 1;
        else
            high = pos - 1;
    }
    return low;
}

static int search_range(LowerBound lower_bound, const int *t, int n, int key,
                        int *first, Counter *c)
{
    int begin = lower_bound(t, n, key, c);
    int end = lower_bound(t, n, key + 1, c);

    *first = begin;
    return end - begin;
}

static void build_index(const int *t, int n, IndexEntry *index, int m)
{
    int b;

    for (b = 0; b < m; b++)
    {
        int start = (int)((long long)b * n / m);
        int end = (int)((long long)(b + 1) * n / m);

        index[b].start = start;
        index[b].max_total = t[end - 1];
    }
}

static int index_search(const int *t, int n, const IndexEntry *index, int m, int key,
                        int *first, IndexCounter *c)
{
    int b = 0;
    int i;
    int end;
    int count;

    while (b < m)
    {
        c->index_comparisons++;
        if (index[b].max_total >= key)
            break;
        b++;
    }
    if (b == m)
        return 0;

    i = index[b].start;
    end = b + 1 < m ? index[b + 1].start : n;
    while (i < end)
    {
        c->block_comparisons++;
        if (t[i] >= key)
            break;
        i++;
    }

    c->block_comparisons++;
    if (t[i] != key)
        return 0;

    *first = i;
    count = 1;
    for (i = i + 1; i < n; i++)
    {
        c->duplicate_comparisons++;
        if (t[i] != key)
            break;
        count++;
    }
    return count;
}

static double elapsed_ns(clock_t start, clock_t end, long long searches)
{
    return (double)(end - start) * 1e9 / (double)CLOCKS_PER_SEC / (double)searches;
}

static Counter count_searches(LowerBound lb, const int *t, int n, const int *keys, int key_count)
{
    Counter c = {0, 0};
    int k;

    for (k = 0; k < key_count; k++)
    {
        int first;

        sink += search_range(lb, t, n, keys[k], &first, &c);
    }
    return c;
}

static double time_searches(LowerBound lb, const int *t, int n, const int *keys,
                            int key_count, double *min_ns, double *max_ns)
{
    double sum = 0.0;
    int round;

    *min_ns = 1e300;
    *max_ns = 0.0;
    for (round = 0; round < ROUNDS; round++)
    {
        Counter c = {0, 0};
        clock_t start = clock();
        clock_t end;
        int r;
        int k;
        double ns;

        for (r = 0; r < SEARCH_REPEAT; r++)
        {
            for (k = 0; k < key_count; k++)
            {
                int first;

                sink += search_range(lb, t, n, keys[k], &first, &c);
            }
        }
        end = clock();
        ns = elapsed_ns(start, end, (long long)SEARCH_REPEAT * key_count);
        sum += ns;
        if (ns < *min_ns)
            *min_ns = ns;
        if (ns > *max_ns)
            *max_ns = ns;
    }
    return sum / ROUNDS;
}

static void verify_all(const int *t, int n, const int *counts, const int *first_pos)
{
    int key;
    int m_index;

    for (key = -1; key <= MAX_TOTAL + 1; key++)
    {
        Counter c = {0, 0};
        int expected = (key >= 0 && key <= MAX_TOTAL) ? counts[key] : 0;
        int f1 = -1;
        int f2 = -1;
        int c1 = search_range(binary_lower_bound, t, n, key, &f1, &c);
        int c2 = search_range(interpolation_lower_bound, t, n, key, &f2, &c);
        int f4 = -1;
        int c4 = search_range(classic_interpolation_lower_bound, t, n, key, &f4, &c);

        if (c1 != expected || c2 != expected || c4 != expected ||
            (expected > 0 && (f1 != first_pos[key] || f2 != first_pos[key] ||
                              f4 != first_pos[key])))
        {
            fprintf(stderr, "Search mismatch at key %d\n", key);
            exit(EXIT_FAILURE);
        }

        for (m_index = 0; m_index < (int)(sizeof(index_sizes) / sizeof(index_sizes[0])); m_index++)
        {
            int m = index_sizes[m_index] < n ? index_sizes[m_index] : n;
            IndexEntry *index = (IndexEntry *)checked_malloc((size_t)m * sizeof(IndexEntry));
            IndexCounter ic = {0, 0, 0};
            int f3 = -1;
            int c3;

            build_index(t, n, index, m);
            c3 = index_search(t, n, index, m, key, &f3, &ic);
            free(index);
            if (c3 != expected || (expected > 0 && f3 != first_pos[key]))
            {
                fprintf(stderr, "Index search mismatch at key %d, m = %d\n", key, m);
                exit(EXIT_FAILURE);
            }
        }
    }
}

static void print_distribution(const int *counts, int n)
{
    int start;

    printf("Total Score Distribution\n\n");
    printf("%-10s %8s %8s\n", "Range", "Students", "Ratio");
    printf("-----------------------------\n");
    for (start = 0; start <= MAX_TOTAL; start += 25)
    {
        int end = start + 24 > MAX_TOTAL ? MAX_TOTAL : start + 24;
        int sum = 0;
        int v;

        for (v = start; v <= end; v++)
            sum += counts[v];
        printf("%3d - %3d  %8d %7.2f%%\n", start, end, sum, 100.0 * sum / n);
    }
    printf("\n");
}

static void print_method_row(const char *name, Counter c, int key_count, double ns)
{
    printf("%-22s %15.2f %14.2f\n", name, (double)c.comparisons / key_count, ns);
}

static void run_experiment1(const int *t, int n, const int *counts,
                            const int *weighted, const char *data_label)
{
    int all_keys[KEY_COUNT];
    int success_keys[KEY_COUNT];
    int failure_keys[KEY_COUNT];
    int success_count = 0;
    int failure_count = 0;
    int key;
    Counter bc;
    Counter ic;
    double b_ns;
    double i_ns;
    double b_min;
    double b_max;
    double i_min;
    double i_max;
    int start;

    for (key = 0; key <= MAX_TOTAL; key++)
    {
        all_keys[key] = key;
        if (counts[key] > 0)
            success_keys[success_count++] = key;
        else
            failure_keys[failure_count++] = key;
    }

    bc = count_searches(binary_lower_bound, t, n, all_keys, KEY_COUNT);
    ic = count_searches(interpolation_lower_bound, t, n, all_keys, KEY_COUNT);
    b_ns = time_searches(binary_lower_bound, t, n, all_keys, KEY_COUNT, &b_min, &b_max);
    i_ns = time_searches(interpolation_lower_bound, t, n, all_keys, KEY_COUNT, &i_min, &i_max);

    printf("Data : %s\n", data_label);
    printf("Keys : every total 0..%d (%d keys: %d found, %d not found)\n",
           MAX_TOTAL, KEY_COUNT, success_count, failure_count);
    printf("Each key searched %d times x %d rounds\n\n", SEARCH_REPEAT, ROUNDS);
    printf("%-22s %15s %14s\n", "Method", "Avg.Comparisons", "Avg.Time(ns)");
    printf("----------------------------------------------------\n");
    print_method_row("Binary Search", bc, KEY_COUNT, b_ns);
    print_method_row("Interpolation Search", ic, KEY_COUNT, i_ns);
    printf("\nTime range over %d rounds (ns) : Binary %.2f ~ %.2f, Interpolation %.2f ~ %.2f\n",
           ROUNDS, b_min, b_max, i_min, i_max);
    {
        Counter cc = count_searches(classic_interpolation_lower_bound, t, n, all_keys, KEY_COUNT);
        double c_min;
        double c_max;
        double c_ns = time_searches(classic_interpolation_lower_bound, t, n, all_keys, KEY_COUNT,
                                    &c_min, &c_max);

        printf("Reference - classic interpolation formula : %.2f comparisons, %.2f probes, %.2f ns\n\n",
               (double)cc.comparisons / KEY_COUNT, (double)cc.probes / KEY_COUNT, c_ns);
    }

    printf("%-26s %10s %12s %12s %12s\n", "Key Group", "Keys", "Binary Cmp", "Interp Cmp",
           "Interp Probe");
    printf("------------------------------------------------------------------------------\n");
    {
        Counter b1 = count_searches(binary_lower_bound, t, n, success_keys, success_count);
        Counter i1 = count_searches(interpolation_lower_bound, t, n, success_keys, success_count);
        Counter b2 = count_searches(binary_lower_bound, t, n, failure_keys, failure_count);
        Counter i2 = count_searches(interpolation_lower_bound, t, n, failure_keys, failure_count);
        Counter b3 = count_searches(binary_lower_bound, t, n, weighted, WEIGHTED_KEY_COUNT);
        Counter i3 = count_searches(interpolation_lower_bound, t, n, weighted, WEIGHTED_KEY_COUNT);

        printf("%-26s %10d %12.2f %12.2f %12.2f\n", "Found (success)", success_count,
               (double)b1.comparisons / success_count, (double)i1.comparisons / success_count,
               (double)i1.probes / success_count);
        if (failure_count > 0)
            printf("%-26s %10d %12.2f %12.2f %12.2f\n", "Not found (failure)", failure_count,
                   (double)b2.comparisons / failure_count, (double)i2.comparisons / failure_count,
                   (double)i2.probes / failure_count);
        printf("%-26s %10d %12.2f %12.2f %12.2f\n", "Random student's total", WEIGHTED_KEY_COUNT,
               (double)b3.comparisons / WEIGHTED_KEY_COUNT,
               (double)i3.comparisons / WEIGHTED_KEY_COUNT,
               (double)i3.probes / WEIGHTED_KEY_COUNT);
        printf("%-26s %10s %12.2f %12s %12.2f\n", "All keys (probes)", "",
               (double)bc.probes / KEY_COUNT, "", (double)ic.probes / KEY_COUNT);
    }

    printf("\nBy key range (all keys)\n\n");
    printf("%-10s %9s %12s %12s %12s\n", "Key Range", "Students", "Binary Cmp", "Interp Cmp",
           "Interp Probe");
    printf("-------------------------------------------------------------\n");
    for (start = 0; start <= MAX_TOTAL; start += REGION_WIDTH)
    {
        int end = start + REGION_WIDTH - 1 > MAX_TOTAL ? MAX_TOTAL : start + REGION_WIDTH - 1;
        int keys[KEY_COUNT];
        int key_count = 0;
        int students = 0;
        Counter b;
        Counter i;

        for (key = start; key <= end; key++)
        {
            keys[key_count++] = key;
            students += counts[key];
        }
        b = count_searches(binary_lower_bound, t, n, keys, key_count);
        i = count_searches(interpolation_lower_bound, t, n, keys, key_count);
        printf("%3d - %3d  %9d %12.2f %12.2f %12.2f\n", start, end, students,
               (double)b.comparisons / key_count, (double)i.comparisons / key_count,
               (double)i.probes / key_count);
    }
    printf("\n");
}

static void run_experiment2(const int *t, int n)
{
    int keys[KEY_COUNT];
    int key;
    int s;
    int best_cmp_m = 0;
    int best_time_m = 0;
    double best_cmp = 1e300;
    double best_time = 1e300;
    int size_count = (int)(sizeof(index_sizes) / sizeof(index_sizes[0]));

    for (key = 0; key <= MAX_TOTAL; key++)
        keys[key] = key;

    printf("Keys : every total 0..%d (%d keys), same keys for every m\n", MAX_TOTAL, KEY_COUNT);
    printf("Search time : each key searched %d times x %d rounds\n", INDEX_REPEAT, ROUNDS);
    printf("Build time  : index built %d times x %d rounds\n\n", BUILD_REPEAT, ROUNDS);
    printf("%-14s %15s %12s %10s %10s %10s %13s\n", "Index Size (m)", "Avg.Comparisons",
           "Avg.Time(ns)", "Index Cmp", "Block Cmp", "Dup Cmp", "Build Time(ns)");
    printf("----------------------------------------------------------------------------------------------\n");

    for (s = 0; s < size_count; s++)
    {
        int m = index_sizes[s] < n ? index_sizes[s] : n;
        IndexEntry *index = (IndexEntry *)checked_malloc((size_t)m * sizeof(IndexEntry));
        IndexCounter c = {0, 0, 0};
        double search_sum = 0.0;
        double build_sum = 0.0;
        double avg_cmp;
        double avg_ns;
        double build_ns;
        int round;
        int k;

        build_index(t, n, index, m);
        for (k = 0; k < KEY_COUNT; k++)
        {
            int first;

            sink += index_search(t, n, index, m, keys[k], &first, &c);
        }

        for (round = 0; round < ROUNDS; round++)
        {
            IndexCounter tc = {0, 0, 0};
            clock_t start;
            clock_t end;
            int r;

            start = clock();
            for (r = 0; r < BUILD_REPEAT; r++)
            {
                build_index(t, n, index, m);
                sink += index[m - 1].max_total;
            }
            end = clock();
            build_sum += elapsed_ns(start, end, BUILD_REPEAT);

            start = clock();
            for (r = 0; r < INDEX_REPEAT; r++)
            {
                for (k = 0; k < KEY_COUNT; k++)
                {
                    int first;

                    sink += index_search(t, n, index, m, keys[k], &first, &tc);
                }
            }
            end = clock();
            search_sum += elapsed_ns(start, end, (long long)INDEX_REPEAT * KEY_COUNT);
        }

        avg_cmp = (double)(c.index_comparisons + c.block_comparisons + c.duplicate_comparisons) /
                  KEY_COUNT;
        avg_ns = search_sum / ROUNDS;
        build_ns = build_sum / ROUNDS;

        printf("%-14d %15.2f %12.2f %10.2f %10.2f %10.2f %13.2f\n", m, avg_cmp, avg_ns,
               (double)c.index_comparisons / KEY_COUNT, (double)c.block_comparisons / KEY_COUNT,
               (double)c.duplicate_comparisons / KEY_COUNT, build_ns);

        if (avg_cmp < best_cmp)
        {
            best_cmp = avg_cmp;
            best_cmp_m = m;
        }
        if (avg_ns < best_time)
        {
            best_time = avg_ns;
            best_time_m = m;
        }
        free(index);
    }

    printf("\nBest Index Size : %d (fewest comparisons, %.2f)\n", best_cmp_m, best_cmp);
    printf("Best Index Size by time : %d (%.2f ns)\n", best_time_m, best_time);
}

int main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] : DEFAULT_CSV;
    StudentList list;
    Student *sorted;
    int counts[KEY_COUNT];
    int first_pos[KEY_COUNT];
    int *totals;
    int *uniform;
    int weighted[WEIGHTED_KEY_COUNT];
    int uniform_counts[KEY_COUNT];
    int i;
    int n;

    if (!load_students(path, &list) || list.count == 0)
    {
        fprintf(stderr, "Cannot read student data: %s\n", path);
        return EXIT_FAILURE;
    }
    n = list.count;

    sorted = sort_by_total(&list, counts, first_pos);
    totals = (int *)checked_malloc((size_t)n * sizeof(int));
    for (i = 0; i < n; i++)
        totals[i] = sorted[i].total;
    for (i = 1; i < n; i++)
    {
        if (totals[i - 1] > totals[i])
        {
            fprintf(stderr, "Sort failed.\n");
            return EXIT_FAILURE;
        }
    }
    for (i = 0; i < WEIGHTED_KEY_COUNT; i++)
        weighted[i] = list.items[random_below(n)].total;

    verify_all(totals, n, counts, first_pos);

    printf("Students loaded : %d (%s)\n", n, path);
    printf("Total range     : %d ~ %d (sorted by total, ties kept in ID order)\n",
           totals[0], totals[n - 1]);
    printf("Verification    : Binary, Interpolation and Index search found the same students\n");
    printf("                  for every key -1..%d and every m\n\n", MAX_TOTAL + 1);

    {
        int key = totals[n / 2];
        int f = first_pos[key];

        printf("Example : total %d -> %d students (positions %d..%d)\n", key, counts[key], f,
               f + counts[key] - 1);
        for (i = f; i < f + counts[key] && i < f + 3; i++)
            printf("  ID %d  %-10s  %3d %3d %3d  Total %d\n", sorted[i].id, sorted[i].name,
                   sorted[i].korean, sorted[i].english, sorted[i].math, sorted[i].total);
        printf("  ...\n\n");
    }

    print_distribution(counts, n);

    printf("[Experiment 1]\n\n");
    run_experiment1(totals, n, counts, weighted, "student totals (CSV)");

    uniform = (int *)checked_malloc((size_t)n * sizeof(int));
    for (i = 0; i < KEY_COUNT; i++)
        uniform_counts[i] = 0;
    for (i = 0; i < n; i++)
    {
        uniform[i] = (int)((long long)i * KEY_COUNT / n);
        uniform_counts[uniform[i]]++;
    }
    for (i = 0; i < WEIGHTED_KEY_COUNT; i++)
        weighted[i] = uniform[random_below(n)];
    printf("[Experiment 1 - Reference] Same size, totals spread evenly over 0..%d\n\n", MAX_TOTAL);
    run_experiment1(uniform, n, uniform_counts, weighted, "synthetic uniform totals");

    printf("[Experiment 2]\n\n");
    run_experiment2(totals, n);

    free(uniform);
    free(totals);
    free(sorted);
    for (i = 0; i < n; i++)
        free(list.items[i].name);
    free(list.items);
    return 0;
}