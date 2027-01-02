#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "matrix.h"

static matrix_struct *alloc_matrix(unsigned int rows, unsigned int cols) {
    matrix_struct *m = malloc(sizeof(matrix_struct));
    if (m == NULL) {
        abort();
    }
    m->rows = rows;
    m->cols = cols;
    m->mat_data = calloc(rows, sizeof(double *));
    for (unsigned int i = 0; i < rows; i++) {
        m->mat_data[i] = calloc(cols, sizeof(double));
    }
    return m;
}

static void ref_ijk(const matrix_struct *a, const matrix_struct *b,
                    matrix_struct *c, unsigned int r0, unsigned int r1) {
    for (unsigned int i = r0; i < r1; i++) {
        for (unsigned int j = 0; j < c->cols; j++) {
            for (unsigned int k = 0; k < a->cols; k++) {
                c->mat_data[i][j] += a->mat_data[i][k] * b->mat_data[k][j];
            }
        }
    }
}

static double det_val(unsigned int i, unsigned int j, unsigned int salt) {
    uint64_t x = ((uint64_t)i * 6364136223846793005ULL) ^
                 ((uint64_t)j * 1442695040888963407ULL) ^
                 ((uint64_t)salt * 2685821657736338717ULL);
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdULL;
    x ^= x >> 33;
    return ((double)(x & 0xffffffffULL) / 4294967296.0) * 9999.0 - 1000.0;
}

static void check_matmul_case(unsigned int m, unsigned int k, unsigned int n,
                              unsigned int r0, unsigned int r1) {
    matrix_struct *a = alloc_matrix(m, k);
    matrix_struct *b = alloc_matrix(k, n);
    matrix_struct *c_ref = alloc_matrix(m, n);
    matrix_struct *c_opt = alloc_matrix(m, n);

    for (unsigned int i = 0; i < m; i++) {
        for (unsigned int p = 0; p < k; p++) {
            a->mat_data[i][p] = det_val(i, p, 1);
        }
    }
    for (unsigned int p = 0; p < k; p++) {
        for (unsigned int j = 0; j < n; j++) {
            b->mat_data[p][j] = det_val(p, j, 2);
        }
    }
    /* Sentinel values outside [r0, r1) verify row-range isolation. */
    for (unsigned int i = 0; i < m; i++) {
        if (i < r0 || i >= r1) {
            for (unsigned int j = 0; j < n; j++) {
                c_ref->mat_data[i][j] = -42.5;
                c_opt->mat_data[i][j] = -42.5;
            }
        }
    }

    ref_ijk(a, b, c_ref, r0, r1);
    multiply_matrix_rows(a, b, c_opt, r0, r1);

    for (unsigned int i = 0; i < m; i++) {
        for (unsigned int j = 0; j < n; j++) {
            uint64_t b1, b2;
            memcpy(&b1, &c_ref->mat_data[i][j], sizeof(b1));
            memcpy(&b2, &c_opt->mat_data[i][j], sizeof(b2));
            if (b1 != b2) {
                fprintf(stderr, "FAIL matmul (%ux%ux%u [%u,%u)) at (%u,%u): got %.17g want %.17g\n",
                        m, k, n, r0, r1, i, j, c_opt->mat_data[i][j], c_ref->mat_data[i][j]);
                exit(EXIT_FAILURE);
            }
        }
    }

    free_matrix(a);
    free_matrix(b);
    free_matrix(c_ref);
    free_matrix(c_opt);
}

static void check_io_roundtrip_and_print(void) {
    /* Verify get_matrix_struct against known rectangular values and file sizes > 64 KiB. */
    const unsigned int rows = 75;
    const unsigned int cols = 71;
    FILE *f = fopen("data/.test_matrix_in.tmp", "wb");
    if (f == NULL) {
        perror("fopen");
        exit(EXIT_FAILURE);
    }
    matrix_struct *expected = alloc_matrix(rows, cols);
    for (unsigned int i = 0; i < rows; i++) {
        for (unsigned int j = 0; j < cols; j++) {
            double v = det_val(i, j, 9);
            char cell[64];
            snprintf(cell, sizeof(cell), "%.12g", v);
            expected->mat_data[i][j] = strtod(cell, NULL);
            fputs(cell, f);
            fputc(j + 1 < cols ? '\t' : '\n', f);
        }
    }
    fclose(f);

    matrix_struct *loaded = get_matrix_struct("data/.test_matrix_in.tmp");
    remove("data/.test_matrix_in.tmp");
    if (loaded->rows != rows || loaded->cols != cols) {
        fprintf(stderr, "FAIL get_matrix_struct dims: got %ux%u want %ux%u\n",
                loaded->rows, loaded->cols, rows, cols);
        exit(EXIT_FAILURE);
    }
    for (unsigned int i = 0; i < rows; i++) {
        for (unsigned int j = 0; j < cols; j++) {
            uint64_t b1, b2;
            memcpy(&b1, &expected->mat_data[i][j], sizeof(b1));
            memcpy(&b2, &loaded->mat_data[i][j], sizeof(b2));
            if (b1 != b2) {
                fprintf(stderr, "FAIL get_matrix_struct (%u,%u)\n", i, j);
                exit(EXIT_FAILURE);
            }
        }
    }
    free_matrix(expected);
    free_matrix(loaded);

    /* Verify print_matrix exact byte output across normal, negative, carry, tie, large, NaN, Inf. */
    double edge_vals[] = {
        0.0, -0.0, 1e-308, -1e-308, 1e-9, -1e-9,
        4.999999e-7, -4.999999e-7, 5.0e-7, -5.0e-7, 5.000001e-7, -5.000001e-7,
        0.9999994, 0.9999995, 0.9999996, -0.9999995, -0.9999996,
        999999.9999999, -999999.9999999,
        1.0 / 128.0, -1.0 / 128.0, 3.0 / 256.0, 25000000000.0 + 7.0 / 262144.0,
        4503599627370495.0, -4503599627370495.0,
        4503599627370496.0, -4503599627370496.0,
        1e20, -1e20, INFINITY, -INFINITY, NAN
    };
    unsigned int n_edges = (unsigned int)(sizeof(edge_vals) / sizeof(edge_vals[0]));
    /* Fill > 64 KiB output buffer to exercise multi-flush streaming too. */
    unsigned int p_rows = 128;
    matrix_struct *pm = alloc_matrix(p_rows, n_edges);
    for (unsigned int i = 0; i < p_rows; i++) {
        for (unsigned int j = 0; j < n_edges; j++) {
            pm->mat_data[i][j] = (i == 0) ? edge_vals[j] : det_val(i, j, 17);
        }
    }

    FILE *ref_out = fopen("data/.test_print_ref.tmp", "wb");
    if (ref_out == NULL) {
        perror("fopen");
        exit(EXIT_FAILURE);
    }
    for (unsigned int i = 0; i < pm->rows; i++) {
        for (unsigned int j = 0; j < pm->cols; j++) {
            fprintf(ref_out, "%lf\t", pm->mat_data[i][j]);
        }
        fputc('\n', ref_out);
    }
    fclose(ref_out);

    fflush(stdout);
    int saved_stdout = dup(STDOUT_FILENO);
    if (saved_stdout < 0) {
        perror("dup");
        exit(EXIT_FAILURE);
    }
    if (freopen("data/.test_print_got.tmp", "wb", stdout) == NULL) {
        perror("freopen");
        exit(EXIT_FAILURE);
    }
    print_matrix(pm);
    fflush(stdout);
    if (dup2(saved_stdout, STDOUT_FILENO) < 0) {
        perror("dup2");
        exit(EXIT_FAILURE);
    }
    close(saved_stdout);

    FILE *f1 = fopen("data/.test_print_ref.tmp", "rb");
    FILE *f2 = fopen("data/.test_print_got.tmp", "rb");
    if (f1 == NULL || f2 == NULL) {
        fprintf(stderr, "FAIL open print compare files\n");
        exit(EXIT_FAILURE);
    }
    int c1, c2;
    size_t off = 0;
    do {
        c1 = fgetc(f1);
        c2 = fgetc(f2);
        if (c1 != c2) {
            fprintf(stderr, "FAIL print_matrix mismatch at byte %zu: got %d want %d\n", off, c2, c1);
            exit(EXIT_FAILURE);
        }
        off++;
    } while (c1 != EOF);
    fclose(f1);
    fclose(f2);
    remove("data/.test_print_ref.tmp");
    remove("data/.test_print_got.tmp");
    free_matrix(pm);
}

int main(void) {
    /* Exactness across odd, tail, rectangular, multi-tile (>64), and partial row ranges. */
    check_matmul_case(1, 1, 1, 0, 1);
    check_matmul_case(2, 3, 2, 0, 2);
    check_matmul_case(3, 5, 7, 0, 3);
    check_matmul_case(5, 7, 13, 1, 4);
    check_matmul_case(7, 3, 257, 0, 7);
    check_matmul_case(7, 3, 257, 2, 6);
    check_matmul_case(67, 71, 69, 0, 67);
    check_matmul_case(67, 71, 69, 13, 52);
    check_matmul_case(131, 129, 133, 0, 131);

    check_io_roundtrip_and_print();
    fprintf(stderr, "PASS: all matrix tests passed\n");
    return 0;
}
