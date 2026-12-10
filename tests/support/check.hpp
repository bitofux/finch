/*
 * PROJECT : FINCH
 * FILE    : check.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-09
 * BRIEF   : 
 */

#ifndef CHECK_HPP
#define CHECK_HPP

#include <cstdlib>
#include <iostream>

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::cerr << __FILE__ << ":" << __LINE__ << " FAILED: " #cond << std::endl;            \
            std::exit(1);                                                                          \
        }                                                                                          \
    } while (0)

#endif // CHECK_HPP
