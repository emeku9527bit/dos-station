/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef ELF_DOS_PICO_MATH_H
#define ELF_DOS_PICO_MATH_H

double fabs(double value);
double copysign(double magnitude, double sign);
double frexp(double value, int *exponent);
double floor(double value);
double ceil(double value);
double trunc(double value);
double round(double value);

#endif
