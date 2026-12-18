# 透传系统 version.dll 的全部 17 个导出函数。
# 热路径只读取已解析的函数指针并尾调用跳转，不改动栈帧、参数与 LastError。
.text

.macro forward index, name
.globl _proxy_\name
_proxy_\name:
    movl _versionProcs + \index * 4, %eax
    testl %eax, %eax
    jnz 1f
    pushl %ecx
    pushl %edx
    pushl $\index
    call _resolveVersionProc
    addl $4, %esp
    popl %edx
    popl %ecx
    testl %eax, %eax
    jz 2f
1:
    jmp *%eax
2:
    xorl %eax, %eax
    ret
.endm

forward 0, GetFileVersionInfoA
forward 1, GetFileVersionInfoByHandle
forward 2, GetFileVersionInfoExA
forward 3, GetFileVersionInfoExW
forward 4, GetFileVersionInfoSizeA
forward 5, GetFileVersionInfoSizeExA
forward 6, GetFileVersionInfoSizeExW
forward 7, GetFileVersionInfoSizeW
forward 8, GetFileVersionInfoW
forward 9, VerFindFileA
forward 10, VerFindFileW
forward 11, VerInstallFileA
forward 12, VerInstallFileW
forward 13, VerLanguageNameA
forward 14, VerLanguageNameW
forward 15, VerQueryValueA
forward 16, VerQueryValueW
