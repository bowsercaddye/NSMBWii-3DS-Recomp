	.text
	.globl k
k:
	slwi r30, r6, 3
	bl f_callee
	lfs f4, 8(r8)
	mcrf cr6, cr1
	lbz r7, -8(r9)
	neg r31, r5
	li r12, 1
	mtctr r10
	li r9, 3
	mtctr r9
1:
	add. r3, r7, r7
	cmpw cr7, r30, r30
	bdnz 1b
	cmplwi cr2, r5, 5062
	stb r8, -16(r7)
	mcrf cr0, cr0
	crnand 23, 8, 12
	cmpw cr0, r7, r8
	xor r11, r3, r30
	add. r12, r7, r3
	mcrf cr0, cr2
	xor r8, r7, r30
	lfs f4, 4(r7)
	li r11, 1
	mtctr r11
	li r9, 3
	mtctr r9
2:
	cmpw cr6, r8, r31
	bdnz 2b
	subf r9, r30, r31
	cmpwi cr2, r4, 20275
	subf r31, r8, r9
	slwi r9, r10, 10
	add r8, r30, r9
	fcmpu cr7, f5, f2
	addi r30, r4, 12308
	xori r31, r7, 12899
	blr
k_end:
f_callee:
	blr
