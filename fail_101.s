	.text
	.globl k
k:
	add. r11, r9, r9
	lfs f2, 8(r6)
	addi r31, r6, -8301
	li r11, 1
	mtctr r4
	li r9, 3
	mtctr r9
1:
	stw r30, 4(r9)
	bdnz 1b
	addi r11, r12, 26373
	lhz r7, -12(r4)
	ori r31, r6, 16907
	stfs f0, 0(r7)
	blr
k_end:
f_callee:
	blr
