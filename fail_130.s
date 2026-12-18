	.text
	.globl k
k:
	addi r3, r31, 31463
	stb r11, 4(r6)
	lhz r5, -4(r3)
	lwz r10, 4(r12)
	lwz r9, -16(r12)
	rlwinm. r9, r10, 1, 4, 22
	ori r11, r9, 99
	srawi r31, r9, 22
	fcmpu cr6, f6, f5
	rlwinm r11, r11, 8, 0, 25
	blr
k_end:
f_callee:
	blr
