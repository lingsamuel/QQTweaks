# 两个入口均位于 QQ 选好文件、完成 IsFileExist 调用后的 test eax,eax。
# ecx 是刚弹出的候选路径，eax 是检查结果。保留它们供原分支使用。
# 放弃更新时走该函数已有的成功清理路径，释放 CTXBSTR 和图片接口。
.text
.macro guard name, picture, guid, failure
.globl _\name
_\name:
    pushl %eax
    pushl %ecx
    \guid
    pushl \picture(%ebp)
    pushl \failure(%ebp)
    call _keepPreview
    addl $12, %esp
    testl %eax, %eax
    popl %ecx
    popl %eax
    jz 1f
    movb $1, %bl
    jmp *_\name\()Cleanup
1:
    jmp *_\name\()Original
.endm

# ChatRichEdit 在栈上保存 GUID 副本，MsgCtrl 接收 GUID 指针。
.macro richGuid
    leal -0x7c(%ebp), %edx
    pushl %edx
.endm
.macro msgGuid
    pushl 8(%ebp)
.endm
guard richGuard, -0x128, richGuid, 0x24
guard msgGuard, -0xd8, msgGuid, 0x14
