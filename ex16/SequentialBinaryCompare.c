#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEFAULT_CSV "dataset_id_ascending.csv"
#define LINE_SIZE 1024
#define K_MAX 10000
#define EXISTING_PERCENT 80
#define FAKE_NAME_LENGTH 7

#ifndef SEED
#define SEED 20261126ULL
#endif

typedef struct {
    int id;
    char *name;
    char gender;
    int korean;
    int english;
    int math;
    int total;
    int index;
} Student;

typedef struct {
    Student *items;
    int count;
    int capacity;
} StudentList;

typedef struct {
    int *items;
    int count;
} Matches;

static const int k_values[] = {
    1, 5, 10, 15, 20, 25, 30, 50, 100, 200, 500, 1000, 2000, 5000, 10000
};

static unsigned long long rng_state = SEED;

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

static int compare_names(const char *a, const char *b, unsigned long long *comparisons)
{
    (*comparisons)++;
    return strcmp(a, b);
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
        s.total = s.korean + s.english + s.math;
        s.index = list->count;
        add_student(list, &s);
    }

    fclose(file);
    return 1;
}

static void swap_students(Student *a, Student *b)
{
    Student temp = *a;

    *a = *b;
    *b = temp;
}

static void quick_sort(Student *a, int low, int high, unsigned long long *comparisons)
{
    while (low < high)
    {
        int mid = low + (high - low) / 2;
        const char *pivot;
        int i;
        int j;

        if (compare_names(a[mid].name, a[low].name, comparisons) < 0)
            swap_students(&a[mid], &a[low]);
        if (compare_names(a[high].name, a[low].name, comparisons) < 0)
            swap_students(&a[high], &a[low]);
        if (compare_names(a[high].name, a[mid].name, comparisons) < 0)
            swap_students(&a[high], &a[mid]);

        pivot = a[mid].name;
        i = low;
        j = high;
        while (i <= j)
        {
            while (compare_names(a[i].name, pivot, comparisons) < 0)
                i++;
            while (compare_names(pivot, a[j].name, comparisons) < 0)
                j--;
            if (i <= j)
            {
                if (i < j)
                    swap_students(&a[i], &a[j]);
                i++;
                j--;
            }
        }

        if (j - low < high - i)
        {
            quick_sort(a, low, j, comparisons);
            low = i;
        }
        else
        {
            quick_sort(a, i, high, comparisons);
            high = j;
        }
    }
}

static void sequential_search(const Student *a, int n, const char *name,
                              Matches *result, unsigned long long *comparisons)
{
    int i;

    result->count = 0;
    for (i = 0; i < n; i++)
    {
        if (compare_names(a[i].name, name, comparisons) == 0)
            result->items[result->count++] = i;
    }
}

static void binary_search(const Student *a, int n, const char *name,
                          Matches *result, unsigned long long *comparisons)
{
    int low = 0;
    int high = n;
    int i;

    result->count = 0;
    while (low < high)
    {
        int mid = low + (high - low) / 2;

        if (compare_names(a[mid].name, name, comparisons) < 0)
            low = mid + 1;
        else
            high = mid;
    }

    for (i = low; i < n; i++)
    {
        if (compare_names(a[i].name, name, comparisons) != 0)
            break;
        result->items[result->count++] = i;
    }
}

static void to_original_order(const Student *a, Matches *m)
{
    int i;
    int j;

    for (i = 0; i < m->count; i++)
        m->items[i] = a[m->items[i]].index;
    for (i = 1; i < m->count; i++)
    {
        int value = m->items[i];

        j = i;
        while (j > 0 && m->items[j - 1] > value)
        {
            m->items[j] = m->items[j - 1];
            j--;
        }
        m->items[j] = value;
    }
}

static int same_matches(const Matches *a, const Matches *b)
{
    int i;

    if (a->count != b->count)
        return 0;
    for (i = 0; i < a->count; i++)
    {
        if (a->items[i] != b->items[i])
            return 0;
    }
    return 1;
}

static Student *sorted_copy(const StudentList *list, unsigned long long *comparisons)
{
    Student *copy = (Student *)checked_malloc((size_t)list->count * sizeof(Student));

    memcpy(copy, list->items, (size_t)list->count * sizeof(Student));
    if (list->count > 1)
        quick_sort(copy, 0, list->count - 1, comparisons);
    return copy;
}

static int name_exists(const Student *sorted, int n, const char *name, Matches *buffer)
{
    unsigned long long unused = 0;

    binary_search(sorted, n, name, buffer, &unused);
    return buffer->count > 0;
}

static char **make_queries(const StudentList *list, const Student *sorted, int count,
                           Matches *buffer, int *missing_count)
{
    char **queries = (char **)checked_malloc((size_t)count * sizeof(char *));
    int i;

    *missing_count = 0;
    for (i = 0; i < count; i++)
    {
        if (random_below(100) < EXISTING_PERCENT)
        {
            queries[i] = copy_text(list->items[random_below(list->count)].name);
        }
        else
        {
            char fake[FAKE_NAME_LENGTH + 1];
            int c;

            do
            {
                fake[0] = (char)('A' + random_below(26));
                for (c = 1; c < FAKE_NAME_LENGTH; c++)
                    fake[c] = (char)('a' + random_below(26));
                fake[FAKE_NAME_LENGTH] = '\0';
            } while (name_exists(sorted, list->count, fake, buffer));

            queries[i] = copy_text(fake);
            (*missing_count)++;
        }
    }
    return queries;
}

static void print_search_result(const StudentList *list, const Student *sorted,
                                const char *name, Matches *seq, Matches *bin)
{
    unsigned long long unused = 0;
    int i;

    sequential_search(list->items, list->count, name, seq, &unused);
    binary_search(sorted, list->count, name, bin, &unused);
    to_original_order(sorted, bin);

    printf("Search Result\n");
    if (seq->count == 0)
    {
        printf("Name    : %s\n", name);
        printf("Not found\n");
    }
    for (i = 0; i < seq->count; i++)
    {
        const Student *s = &list->items[seq->items[i]];

        if (seq->count > 1)
            printf("[%d/%d]\n", i + 1, seq->count);
        printf("ID      : %d\n", s->id);
        printf("Name    : %s\n", s->name);
        printf("Korean  : %d\n", s->korean);
        printf("English : %d\n", s->english);
        printf("Math    : %d\n", s->math);
        printf("Total   : %d\n", s->total);
        if (i + 1 < seq->count)
            printf("\n");
    }
    printf("Sequential = Binary : %s\n\n", same_matches(seq, bin) ? "MATCH" : "MISMATCH");

    if (!same_matches(seq, bin))
        exit(EXIT_FAILURE);
}

static const char *most_duplicated_name(const Student *sorted, int n)
{
    const char *best = sorted[0].name;
    int best_run = 1;
    int run = 1;
    int i;

    for (i = 1; i < n; i++)
    {
        run = strcmp(sorted[i].name, sorted[i - 1].name) == 0 ? run + 1 : 1;
        if (run > best_run)
        {
            best_run = run;
            best = sorted[i].name;
        }
    }
    return best;
}

static int run_experiment(const StudentList *list, char **queries, int k,
                          Matches *seq, Matches *bin,
                          unsigned long long *sequential_total,
                          unsigned long long *binary_total,
                          unsigned long long *sort_cost)
{
    unsigned long long sort_comparisons = 0;
    unsigned long long search_comparisons = 0;
    Student *sorted;
    int i;

    *sequential_total = 0;
    sorted = sorted_copy(list, &sort_comparisons);

    for (i = 0; i < k; i++)
    {
        sequential_search(list->items, list->count, queries[i], seq, sequential_total);
        binary_search(sorted, list->count, queries[i], bin, &search_comparisons);
        to_original_order(sorted, bin);
        if (!same_matches(seq, bin))
        {
            free(sorted);
            return 0;
        }
    }

    *sort_cost = sort_comparisons;
    *binary_total = sort_comparisons + search_comparisons;
    free(sorted);
    return 1;
}

static int find_crossover(const StudentList *list, char **queries, int k_max,
                          Matches *buffer, unsigned long long sort_cost,
                          unsigned long long *seq_at, unsigned long long *bin_at)
{
    unsigned long long sorting = 0;
    unsigned long long sequential = 0;
    unsigned long long binary = sort_cost;
    Student *sorted = sorted_copy(list, &sorting);
    int k;

    for (k = 1; k <= k_max; k++)
    {
        sequential_search(list->items, list->count, queries[k - 1], buffer, &sequential);
        binary_search(sorted, list->count, queries[k - 1], buffer, &binary);
        if (binary < sequential)
        {
            *seq_at = sequential;
            *bin_at = binary;
            free(sorted);
            return k;
        }
    }
    free(sorted);
    return 0;
}

int main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] : DEFAULT_CSV;
    StudentList list;
    Student *reference;
    unsigned long long reference_cost = 0;
    Matches seq;
    Matches bin;
    char **queries;
    int missing;
    int i;
    int crossover;
    unsigned long long seq_at = 0;
    unsigned long long bin_at = 0;
    unsigned long long last_sort_cost = 0;

    if (!load_students(path, &list) || list.count == 0)
    {
        fprintf(stderr, "Cannot read student data: %s\n", path);
        return EXIT_FAILURE;
    }

    seq.items = (int *)checked_malloc((size_t)list.count * sizeof(int));
    bin.items = (int *)checked_malloc((size_t)list.count * sizeof(int));
    reference = sorted_copy(&list, &reference_cost);

    printf("Students loaded : %d (%s)\n\n", list.count, path);

    if (argc > 2)
    {
        for (i = 2; i < argc; i++)
            print_search_result(&list, reference, argv[i], &seq, &bin);
    }
    else
    {
        print_search_result(&list, reference, list.items[0].name, &seq, &bin);
        print_search_result(&list, reference, most_duplicated_name(reference, list.count),
                            &seq, &bin);
        print_search_result(&list, reference, "Nobody", &seq, &bin);
    }

    queries = make_queries(&list, reference, K_MAX, &seq, &missing);

    printf("Comparison Results\n\n");
    printf("Search names : %d (existing %d, not existing %d), seed = %llu\n\n",
           K_MAX, K_MAX - missing, missing, (unsigned long long)SEED);
    printf("%-8s %16s %16s   %s\n", "K", "Sequential", "Quick + Binary", "Fewer");
    printf("------------------------------------------------------------\n");

    for (i = 0; i < (int)(sizeof(k_values) / sizeof(k_values[0])); i++)
    {
        unsigned long long sequential_total;
        unsigned long long binary_total;
        int k = k_values[i];

        if (k > K_MAX)
            break;
        if (!run_experiment(&list, queries, k, &seq, &bin,
                            &sequential_total, &binary_total, &last_sort_cost))
        {
            fprintf(stderr, "Search results differ at K = %d\n", k);
            return EXIT_FAILURE;
        }
        printf("%-8d %16llu %16llu   %s\n", k, sequential_total, binary_total,
               sequential_total < binary_total ? "Sequential" :
               sequential_total > binary_total ? "Quick + Binary" : "Same");
    }

    printf("\nQuick Sort comparisons (once per experiment) : %llu\n", last_sort_cost);
    printf("Sequential comparisons per search           : %d\n", list.count);

    crossover = find_crossover(&list, queries, K_MAX, &seq, last_sort_cost, &seq_at, &bin_at);
    if (crossover > 0)
        printf("Crossover : from K = %d (Sequential %llu > Quick + Binary %llu)\n",
               crossover, seq_at, bin_at);
    else
        printf("Crossover : not reached up to K = %d\n", K_MAX);

    for (i = 0; i < K_MAX; i++)
        free(queries[i]);
    free(queries);
    free(reference);
    free(seq.items);
    free(bin.items);
    for (i = 0; i < list.count; i++)
        free(list.items[i].name);
    free(list.items);
    return 0;
}