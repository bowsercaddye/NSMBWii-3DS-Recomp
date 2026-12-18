	.text
	.globl k
k:
	ori r4, r8, 61947
	ble cr7, 1f
	li r31, 2
	mtctr r5
	li r9, 3
	mtctr r9
2:
	lwz r4, 0(r5)
	bdnz 2b
	li r4, 2
	mtctr r8
	li r9, 3
	mtctr r9
3:
	add. r11, r7, r9
	bdnz 3b
	lha r30, -8(r12)
	srwi r3, r10, 31
	lhz r31, 4(r11)
	lwz r10, -4(r10)
	bgt cr7, 4f
	sth r9, 16(r9)
	addi r31, r5, 11390
	or r4, r6, r5
4:
	stfs f2, 4(r5)
	addi r31, r5, -19531
	stb r12, -16(r31)
1:
	cmpwi cr2, r30, 14044
	blr
k_end:
f_callee:
	blr
