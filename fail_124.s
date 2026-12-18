	.text
	.globl k
k:
	slwi r31, r31, 18
	bgt cr2, 1f
	sth r6, 8(r4)
	fcmpu cr6, f0, f6
	bl f_callee
	ori r7, r5, 18478
	mcrf cr7, cr7
	lfs f6, 8(r31)
	ori r3, r10, 35017
	bge cr1, 2f
	addi r8, r30, -1771
	lfs f1, 8(r5)
	bl f_callee
	rlwinm. r8, r9, 27, 25, 25
	cmpwi cr6, r3, 15885
	add r4, r8, r3
1:
	addi r8, r12, 11586
	rlwinm. r4, r3, 10, 1, 12
	stb r31, -8(r9)
	addi r30, r4, -10088
	fadds. f3, f7, f7
	andi. r31, r30, 47895
	rlwinm r9, r4, 19, 3, 24
	mtcrf 78, r5
2:
	lwz r11, -8(r8)
	blr
k_end:
f_callee:
	blr
