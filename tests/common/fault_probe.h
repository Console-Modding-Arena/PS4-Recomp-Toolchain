// SPDX-License-Identifier: MIT
// A store with a known address and a known resume point, for fault-handling tests: a handler that
// moves rip to ps4r_fault_resume and puts a value in rax makes ps4r_fault_probe return that value.
// Defines symbols: include from one translation unit per program.
#pragma once

#if !defined(__x86_64__)
#error the fault probe is x86-64 assembly
#endif

asm(R"(
  .text
  .globl ps4r_fault_probe
  .type ps4r_fault_probe,@function
ps4r_fault_probe:
  movl $0x1234, (%rdi)
  .globl ps4r_fault_resume
ps4r_fault_resume:
  ret
  .size ps4r_fault_probe, .-ps4r_fault_probe
)");
extern "C" long ps4r_fault_probe(volatile int* target);
extern "C" char ps4r_fault_resume[];
