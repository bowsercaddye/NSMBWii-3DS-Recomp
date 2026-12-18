	.text
	.globl k
k:
	bge cr0, 1f
	fneg. f5, f3
	srawi r9, r12, 4
	subf. r31, r12, r10
	bl f_callee
	mcrxr cr0
	ble cr6, 2f
	add. r9, r4, r4
	or r5, r3, r10
	addi r4, r6, -29326
2:
	bgt cr1, 3f
	mcrf cr6, cr7
	mcrxr cr0
	li r5, 2
	mtctr r12
	li r9, 3
	mtctr r9
4:
	cmpw cr6, r10, r5
	lwz r8, 0(r3)
	bdnz 4b
3:
	rlwinm r5, r31, 14, 5, 6
	add. r12, r9, r11
	cmpwi cr7, r6, 10426
	stfs f4, 4(r9)
	mcrf cr2, cr2
	fadds. f7, f1, f2
1:
	bl f_callee
	add r8, r4, r5
	blr
k_end:
f_callee:
	blr
