	.text
	.globl k
k:
	mcrxr cr7
	li r10, 1
	mtctr r6
	li r9, 3
	mtctr r9
1:
	add. r6, r30, r12
	bdnz 1b
	and r31, r8, r10
	sth r5, 8(r6)
	add r7, r8, r12
	slwi r8, r5, 29
	fcmpu cr0, f2, f6
	fcmpo cr0, f0, f0
	rlwinm r4, r7, 15, 22, 24
	blr
k_end:
f_callee:
	blr
