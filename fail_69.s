	.text
	.globl k
k:
	bge cr2, 1f
	mfcr r4
	fcmpo cr7, f6, f1
	cmplwi cr2, r4, 6680
	subf. r11, r5, r7
	neg. r3, r7
	fabs. f2, f5
	fcmpu cr2, f0, f7
	ori r7, r11, 42719
	subf r11, r12, r30
	lfs f2, 8(r10)
	fcmpo cr6, f7, f5
	rlwinm. r6, r30, 28, 7, 27
	fcmpu cr0, f0, f0
	rlwinm. r7, r31, 9, 0, 4
	lbz r11, -8(r9)
	mcrf cr1, cr2
	extsb r30, r7
	fcmpo cr0, f2, f6
	mcrxr cr2
	fcmpu cr6, f0, f2
	li r7, 3
	mtctr r12
	li r9, 3
	mtctr r9
2:
	cmpw cr0, r6, r9
	add. r10, r10, r31
	bdnz 2b
	add r4, r11, r3
1:
	stb r8, 8(r31)
	ble cr2, 3f
	cmpw cr1, r6, r7
3:
	mcrxr cr2
	add r31, r10, r9
	or. r10, r3, r3
	subf. r4, r10, r6
	lwz r4, -4(r5)
	blr
k_end:
f_callee:
	blr
