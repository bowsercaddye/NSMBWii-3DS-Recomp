	.text
	.globl k
k:
	mfcr r31
	srawi r7, r31, 22
	srawi r30, r30, 20
	stb r7, 16(r4)
	rlwinm. r5, r9, 5, 5, 12
	subf r7, r12, r7
	lwz r9, 12(r5)
	sth r6, -16(r3)
	fcmpu cr1, f5, f1
	xor r11, r10, r10
	blr
k_end:
f_callee:
	blr
