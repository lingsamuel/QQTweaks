# CRichFrameObj::Draw 已按完整尺寸完成布局，接下来才计算临时位图的宽高。
# 原指令从栈帧重新读取 eax、esi 并清零 edx，edi 保留对象地址。
.text
.globl _limitFrame
_limitFrame:
    pushl %edi
    pushl %ebp
    call _clipFrame
    addl $8, %esp
    jmp *_limitFrameOriginal

# 两个分支都已压入 GF 的 7 个参数字。额外传递原始和裁剪后的外框，
# 由包装函数调用原来的 stdcall 虚方法并还原视口，再回到 QQ 的合成阶段。
.macro paint name
.globl _\name
_\name:
    leal -0x34(%ebp), %edx
    pushl %edx
    pushl 0xc(%ebp)
    call _paintVisible
    addl $36, %esp
    jmp *_\name\()Resume
.endm

paint paintThree
paint paintTwo

# 16F0C2，eax 指向装饰虚表，ecx 是接口。内置描边要看到原始四条边
# 在临时画布上的位置。左右各减局部外框的 left，上下各减 top。
# 整图时所得矩形仍为 (0, 0, w, h)。其他装饰沿用 QQ 准备的参数。
.globl _positionBorder
_positionBorder:
    movl 0x14(%eax), %edx
    cmpl _roundBorder, %edx
    jne 1f
    movl 0xc(%ebp), %edx
    movdqu (%edx), %xmm0
    movq -0x34(%ebp), %xmm1
    punpcklqdq %xmm1, %xmm1
    psubd %xmm1, %xmm0
    movdqu %xmm0, -0x14(%ebp)
1:
    jmp *_positionBorderOriginal
