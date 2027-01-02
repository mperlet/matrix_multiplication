#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "matrix.h"

/* L1 tile dimensions: 64x64 doubles = 32 KiB per B tile. */
#define MATMUL_NC 64U
#define MATMUL_KC 64U

matrix_struct *get_matrix_struct(char matrix[]) {
    FILE *myfile = fopen(matrix, "rb");
    if (myfile == NULL) {
        printf("Error: The file you entered could not be found.\n");
        exit(EXIT_FAILURE);
    }

    size_t cap = 65536;
    if (fseek(myfile, 0, SEEK_END) == 0) {
        long fsz = ftell(myfile);
        if (fsz > 0) {
            cap = (size_t)fsz + 1;
        }
        rewind(myfile);
    }

    char *buf = malloc(cap);
    if (buf == NULL) {
        fclose(myfile);
        exit(EXIT_FAILURE);
    }

    size_t len = 0;
    for (;;) {
        if (len + 1 >= cap) {
            cap *= 2;
            char *nbuf = realloc(buf, cap);
            if (nbuf == NULL) {
                free(buf);
                fclose(myfile);
                exit(EXIT_FAILURE);
            }
            buf = nbuf;
        }
        size_t nread = fread(buf + len, 1, cap - len - 1, myfile);
        len += nread;
        if (nread == 0) {
            break;
        }
    }
    buf[len] = '\0';
    fclose(myfile);

    matrix_struct *m = malloc(sizeof(matrix_struct));
    if (m == NULL) {
        free(buf);
        exit(EXIT_FAILURE);
    }
    m->rows = 0;
    m->cols = 0;

    /* Count columns on the first line (tabs + 1) and total rows (newlines). */
    const char *first_nl = memchr(buf, '\n', len);
    size_t first_len = first_nl ? (size_t)(first_nl - buf) : len;
    const char *p = buf;
    const char *first_end = buf + first_len;
    while ((p = memchr(p, '\t', (size_t)(first_end - p))) != NULL) {
        m->cols++;
        p++;
    }
    m->cols++;

    p = buf;
    const char *end_buf = buf + len;
    while ((p = memchr(p, '\n', (size_t)(end_buf - p))) != NULL) {
        m->rows++;
        p++;
    }

    m->mat_data = calloc(m->rows, sizeof(double *));
    for (unsigned int i = 0; i < m->rows; ++i) {
        m->mat_data[i] = calloc(m->cols, sizeof(double));
    }

    const char *cur = buf;
    for (unsigned int x = 0; x < m->rows; x++) {
        for (unsigned int y = 0; y < m->cols; y++) {
            char *next = NULL;
            double v = strtod(cur, &next);
            if (next == cur) {
                break;
            }
            m->mat_data[x][y] = v;
            cur = next;
        }
    }

    free(buf);
    return m;
}

void multiply_matrix_rows(const matrix_struct *m_1, const matrix_struct *m_2,
                          matrix_struct *result_matrix,
                          unsigned int start_row, unsigned int end_row) {
    const unsigned int inner = m_1->cols;
    const unsigned int cols = result_matrix->cols;
    double *const *b_rows = m_2->mat_data;

    for (unsigned int jj = 0; jj < cols; jj += MATMUL_NC) {
        unsigned int j_end = jj + MATMUL_NC < cols ? jj + MATMUL_NC : cols;
        for (unsigned int kk = 0; kk < inner; kk += MATMUL_KC) {
            unsigned int k_end = kk + MATMUL_KC < inner ? kk + MATMUL_KC : inner;
            unsigned int i = start_row;
            for (; i + 2 <= end_row; i += 2) {
                double *restrict c0 = result_matrix->mat_data[i];
                double *restrict c1 = result_matrix->mat_data[i + 1];
                const double *restrict a0 = m_1->mat_data[i];
                const double *restrict a1 = m_1->mat_data[i + 1];
                unsigned int j = jj;
                for (; j + 4 <= j_end; j += 4) {
                    double s00 = c0[j], s01 = c0[j + 1], s02 = c0[j + 2], s03 = c0[j + 3];
                    double s10 = c1[j], s11 = c1[j + 1], s12 = c1[j + 2], s13 = c1[j + 3];
                    for (unsigned int k = kk; k < k_end; k++) {
                        const double v0 = a0[k];
                        const double v1 = a1[k];
                        const double *restrict br = b_rows[k] + j;
                        const double b0 = br[0], b1 = br[1], b2 = br[2], b3 = br[3];
                        s00 += v0 * b0;
                        s01 += v0 * b1;
                        s02 += v0 * b2;
                        s03 += v0 * b3;
                        s10 += v1 * b0;
                        s11 += v1 * b1;
                        s12 += v1 * b2;
                        s13 += v1 * b3;
                    }
                    c0[j] = s00;
                    c0[j + 1] = s01;
                    c0[j + 2] = s02;
                    c0[j + 3] = s03;
                    c1[j] = s10;
                    c1[j + 1] = s11;
                    c1[j + 2] = s12;
                    c1[j + 3] = s13;
                }
                for (; j < j_end; j++) {
                    double s0 = c0[j];
                    double s1 = c1[j];
                    for (unsigned int k = kk; k < k_end; k++) {
                        const double bj = b_rows[k][j];
                        s0 += a0[k] * bj;
                        s1 += a1[k] * bj;
                    }
                    c0[j] = s0;
                    c1[j] = s1;
                }
            }
            for (; i < end_row; i++) {
                double *restrict c0 = result_matrix->mat_data[i];
                const double *restrict a0 = m_1->mat_data[i];
                for (unsigned int k = kk; k < k_end; k++) {
                    const double v0 = a0[k];
                    const double *restrict br = b_rows[k];
                    for (unsigned int j = jj; j < j_end; j++) {
                        c0[j] += v0 * br[j];
                    }
                }
            }
        }
    }
}

/*
 * Fast exact "%lf\t" formatter for finite |val| < 2^52 (IEEE-754 biased
 * exponent < 1023 + 52 = 1075). For |val| < 2^52, ip = (uint64_t)|val| and
 * frac = |val| - ip are exact, and sf = frac * 1e6 < 1e6 has error <= 2^-34
 * (~5.8e-11). Whenever sf is more than 1e-6 away from a half-integer tie,
 * nearest-integer rounding matches exact decimal rounding; values near ties,
 * |val| >= 2^52, NaN, and Inf fall back to snprintf("%lf\t").
 */
static size_t format_double_6_tab(char *dst, size_t avail, double val) {
    uint64_t bits;
    memcpy(&bits, &val, sizeof(bits));
    int neg = (int)(bits >> 63);
    unsigned int exp = (unsigned int)((bits >> 52) & 0x7ffU);

    if (exp < 1075U) {
        double ax = neg ? -val : val;
        uint64_t ip = (uint64_t)ax;
        double sf = (ax - (double)ip) * 1000000.0;
        uint64_t sf_int = (uint64_t)sf;
        double sf_rem = sf - (double)sf_int;
        if (sf_int < 1000000ULL && (sf_rem < 0.499999 || sf_rem > 0.500001)) {
            uint64_t frac = sf_int + (sf_rem > 0.5 ? 1ULL : 0ULL);
            if (frac == 1000000ULL) {
                ip++;
                frac = 0;
            }
            char *p = dst;
            if (neg) {
                *p++ = '-';
            }
            char tmp[24];
            int n = 0;
            do {
                tmp[n++] = (char)('0' + (ip % 10ULL));
                ip /= 10ULL;
            } while (ip > 0);
            while (n > 0) {
                *p++ = tmp[--n];
            }
            *p++ = '.';
            for (int d = 5; d >= 0; d--) {
                p[d] = (char)('0' + (frac % 10ULL));
                frac /= 10ULL;
            }
            p += 6;
            *p++ = '\t';
            return (size_t)(p - dst);
        }
    }

    int w = snprintf(dst, avail, "%lf\t", val);
    return (w > 0 && (size_t)w < avail) ? (size_t)w : 0;
}

void print_matrix(matrix_struct *matrix_to_print) {
    const size_t buf_cap = 65536;
    char *buf = malloc(buf_cap);
    if (buf == NULL) {
        for (unsigned int i = 0; i < matrix_to_print->rows; i++) {
            for (unsigned int j = 0; j < matrix_to_print->cols; j++) {
                printf("%lf\t", matrix_to_print->mat_data[i][j]);
            }
            printf("\n");
        }
        return;
    }

    size_t pos = 0;
    for (unsigned int i = 0; i < matrix_to_print->rows; i++) {
        const double *row = matrix_to_print->mat_data[i];
        for (unsigned int j = 0; j < matrix_to_print->cols; j++) {
            if (pos + 512 > buf_cap) {
                fwrite(buf, 1, pos, stdout);
                pos = 0;
            }
            pos += format_double_6_tab(buf + pos, buf_cap - pos, row[j]);
        }
        if (pos + 1 > buf_cap) {
            fwrite(buf, 1, pos, stdout);
            pos = 0;
        }
        buf[pos++] = '\n';
    }
    if (pos > 0) {
        fwrite(buf, 1, pos, stdout);
    }
    free(buf);
}

void free_matrix(matrix_struct *matrix_to_free) {
    for (unsigned int i = 0; i < matrix_to_free->rows; i++) {
        free(matrix_to_free->mat_data[i]);
    }
    free(matrix_to_free->mat_data);
    free(matrix_to_free);
}
