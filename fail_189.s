	.text
	.globl k
k:
	fcmpu cr6, f3, f2
	mcrxr cr1
	or r31, r30, r5
	addi r30, r30, -23607
	rlwinm r5, r30, 14, 1, 15
	cmplwi cr6, r31, 7474
	bl f_callee
	li r3, 2
	mtctr r12
	li r9, 3
	mtctr r9
1:
	stw r8, 4(r10)
	cmpw cr2, r10, r7
	stw r9, 4(r31)
	bdnz 1b
	bl f_callee
	ori r31, r8, 21154
	lfs f6, -4(r31)
	add r5, r30, r11
	rlwinm r4, r5, 17, 20, 28
	rlwinm. r5, r30, 6, 3, 19
	lfs f1, 4(r8)
	li r5, 3
	mtctr r9
	li r9, 3
	mtctr r9
2:
	add. r31, r3, r11
	stw r30, 4(r11)
	add. r5, r7, r11
	bdnz 2b
	stfs f6, 0(r8)
	stb r10, 4(r10)
	or. r31, r9, r12
	li r11, 2
	mtctr r5
	li r9, 3
	mtctr r9
3:
	stw r31, 4(r7)
	bdnz 3b
	bl f_callee
	cmplwi cr0, r12, 28456
	li r31, 2
	mtctr r5
	li r9, 3
	mtctr r9
4:
	lwz r4, 0(r6)
	add. r11, r3, r10
	bdnz 4b
	subf. r9, r11, r12
	li r9, 2
	mtctr r9
	li r9, 3
	mtctr r9
5:
	stw r9, 4(r10)
	bdnz 5b
	and. r10, r4, r6
	li r30, 1
	mtctr r8
	li r9, 3
	mtctr r9
6:
	cmpw cr2, r5, r9
	add. r30, r4, r31
	bdnz 6b
	lbz r5, 8(r11)
	stw r30, -16(r12)
	slwi r12, r4, 16
	add. r7, r31, r11
	lfs f2, -8(r4)
	add. r31, r8, r9
	cmplwi cr2, r30, 3552
	blr
k_end:
f_callee:
	blr
