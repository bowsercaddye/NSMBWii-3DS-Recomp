	.text
	.globl k
k:
	xor r11, r10, r5
	ori r30, r7, 51776
	cmpwi cr2, r6, 17562
	add r31, r30, r10
	mcrxr cr1
	stb r10, 8(r9)
	add. r8, r12, r8
	lfs f6, -4(r31)
	cmpw cr6, r11, r8
	xor. r3, r9, r31
	lfs f4, -8(r7)
	li r3, 2
	mtctr r31
	li r9, 3
	mtctr r9
1:
	stw r7, 4(r10)
	cmpw cr0, r7, r31
	lwz r7, 0(r4)
	bdnz 1b
	mcrf cr6, cr1
	fcmpu cr2, f6, f0
	crand 18, 4, 1
	andi. r10, r11, 26343
	extsh. r4, r10
	cmpw cr6, r6, r30
	li r7, 2
	mtctr r4
	li r9, 3
	mtctr r9
2:
	cmpw cr0, r8, r10
	add. r9, r30, r11
	bdnz 2b
	stb r8, -16(r31)
	subf. r10, r12, r31
	add r3, r12, r30
	slwi r7, r12, 31
	cmpw cr1, r8, r8
	cmplwi cr0, r30, 9886
	and r30, r5, r12
	cmplw cr0, r31, r31
	xori r31, r7, 44252
	subf r6, r9, r4
	fcmpo cr1, f7, f1
	bgt cr6, 3f
	lwz r10, 8(r6)
3:
	stb r10, 0(r12)
	blr
k_end:
f_callee:
	blr
