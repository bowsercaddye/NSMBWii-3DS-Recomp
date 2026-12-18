	.text
	.globl k
k:
	subf r11, r8, r8
	addi r30, r5, 31720
	crand 11, 21, 6
	stfs f4, 4(r12)
	subf r10, r8, r5
	li r9, 1
	mtctr r12
	li r9, 3
	mtctr r9
1:
	add. r10, r9, r10
	bdnz 1b
	lfs f7, 0(r10)
	subf. r30, r12, r30
	mtcrf 144, r10
	lbz r12, 12(r31)
	subf r5, r4, r9
	beq cr7, 2f
2:
	li r9, 2
	mtctr r11
	li r9, 3
	mtctr r9
3:
	cmpw cr6, r8, r12
	lwz r5, 0(r12)
	lwz r11, 0(r3)
	bdnz 3b
	mcrxr cr6
	li r8, 2
	mtctr r6
	li r9, 3
	mtctr r9
4:
	lwz r6, 0(r4)
	bdnz 4b
	mfcr r12
	stb r30, -16(r6)
	fmuls. f0, f1, f0
	stb r4, -8(r10)
	lwz r6, -12(r9)
	mcrxr cr7
	ble cr7, 5f
5:
	or. r3, r3, r5
	xor. r6, r12, r11
	blr
k_end:
f_callee:
	blr
