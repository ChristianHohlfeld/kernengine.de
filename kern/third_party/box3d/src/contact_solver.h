// SPDX-FileCopyrightText: 2025 Erin Catto
// SPDX-License-Identifier: MIT

#pragma once

#include "math_internal.h"
#include "solver.h"

// This is used to make a contact point fully rigid with no push out for a time of impact.
// It behaves like a speculative contact point that is slightly offset.
#define B3_TOI_RIGID_SEPARATION ( 0.01f * B3_LINEAR_SLOP )

// This is used in combination with B3_TOI_RIGID_SEPARATION to avoid making a deeper contact point rigid in a
// secondary TOI (inner sphere fallback or second triangle). These deeper contact points need the push out.
#define B3_TOI_RIGID_SEPARATION_LIMIT ( -B3_MESH_REST_OFFSET - B3_LINEAR_SLOP )

typedef struct b3ManifoldConstraintPoint
{
	b3Vec3 rA, rB;
	float baseSeparation;
	float relativeVelocity;
	float normalImpulse;
	float totalNormalImpulse;
	float restitutionImpulse;
	float normalMass;
	float leverArm;
	// KERN: compliance - the point's normal speed before the sub-step (its mass resists the change)
	float kernSpeed;
} b3ManifoldConstraintPoint;

typedef struct b3ManifoldConstraint
{
	b3ManifoldConstraintPoint points[B3_MAX_MANIFOLD_POINTS];
	int pointCount;
	b3Vec3 normal;
	b3Vec3 tangent1;
	b3Vec3 tangent2;
	// Friction centers
	b3Vec3 centerA, centerB;
	float twistMass;
	float twistImpulse;
	b3Matrix2 tangentMass;
	b3Vec2 frictionImpulse;
	b3Vec3 rollingImpulse;
	float tangentVelocity1;
	float tangentVelocity2;
	// KERN: compliance - the friction rows' inverse masses before they were inverted (a damper adds to them)
	b3Matrix2 tangentK;
	float twistK;
} b3ManifoldConstraint;

typedef struct b3ContactConstraint
{
	b3ManifoldConstraint* constraints;
	struct b3Contact* contact;
	int indexA;
	int indexB;
	float invMassA, invMassB;
	b3Matrix3 invIA, invIB;
	b3Softness softness;
	b3Matrix3 rollingMass;
	float friction;
	float restitution;
	float rollingResistance;
	// KERN: compliance, for the sub-step h: sigma = h (c + h k) and biasRate = k / (c + h k) of the points'
	// spring k and damper c (0: rigid), and the damper along the surface per point (0: sticks)
	float complianceSigma;
	float complianceBiasRate;
	float slipDamping;
	// and the points' mass m (b3Shape_SetContactMass): sigma has m added, biasRate is h k / sigma, and
	// memory = m / sigma weighs the speed the point had before the sub-step
	float complianceMemory;
	int manifoldCount;
} b3ContactConstraint;

// KERN: compliance. Box3D's soft-constraint coefficients (b3MakeSoft) for a spring and a damper given in
// absolute units instead of a frequency: with a point's effective mass m, a2 = h (c + h k) / m.
static inline b3Softness b3KernPointSoftness( float sigma, float biasRate, float normalMass )
{
	float a2 = normalMass > 0.0f ? sigma / normalMass : 0.0f;
	float a3 = 1.0f / ( 1.0f + a2 );
	return B3_LITERAL( b3Softness ){ .biasRate = biasRate, .massScale = a2 * a3, .impulseScale = a3 };
}

int b3GetWideContactConstraintByteCount( int simdWidth );

// Overflow contacts don't fit into the constraint graph coloring
void b3PrepareContacts_Overflow( b3StepContext* context );
void b3WarmStartContacts_Overflow( b3StepContext* context );
void b3PushContacts_Overflow( b3StepContext* context );
void b3SolveContacts_Overflow( b3StepContext* context );
void b3ApplyRestitution_Overflow( b3StepContext* context );
void b3StoreImpulses_Overflow( b3StepContext* context );

void b3PrepareContacts_Convex( b3SolverBlock block, b3StepContext* context );
void b3WarmStartContacts_Convex( b3SolverBlock block, b3StepContext* context );
void b3PushContacts_Convex( b3SolverBlock block, b3StepContext* context );
void b3SolveContacts_Convex( b3SolverBlock block, b3StepContext* context );
void b3ApplyRestitution_Convex( b3SolverBlock block, b3StepContext* context );
void b3StoreImpulses_Convex( b3SolverBlock block, b3StepContext* context, int workerIndex );

void b3PrepareContacts_ConvexW4( b3SolverBlock block, b3StepContext* context );
void b3WarmStartContacts_ConvexW4( b3SolverBlock block, b3StepContext* context );
void b3PushContacts_ConvexW4( b3SolverBlock block, b3StepContext* context );
void b3SolveContacts_ConvexW4( b3SolverBlock block, b3StepContext* context );
void b3ApplyRestitution_ConvexW4( b3SolverBlock block, b3StepContext* context );
void b3StoreImpulses_ConvexW4( b3SolverBlock block, b3StepContext* context, int workerIndex );
int b3GetWideContactConstraintByteCountW4( void );

void b3PrepareContacts_ConvexW8( b3SolverBlock block, b3StepContext* context );
void b3WarmStartContacts_ConvexW8( b3SolverBlock block, b3StepContext* context );
void b3PushContacts_ConvexW8( b3SolverBlock block, b3StepContext* context );
void b3SolveContacts_ConvexW8( b3SolverBlock block, b3StepContext* context );
void b3ApplyRestitution_ConvexW8( b3SolverBlock block, b3StepContext* context );
void b3StoreImpulses_ConvexW8( b3SolverBlock block, b3StepContext* context, int workerIndex );
int b3GetWideContactConstraintByteCountW8( void );

void b3PrepareContacts_MeshWide( b3SolverBlock block, b3StepContext* context );
void b3WarmStartContacts_MeshWide( b3SolverBlock block, b3StepContext* context );
void b3PushContacts_MeshWide( b3SolverBlock block, b3StepContext* context );
void b3SolveContacts_MeshWide( b3SolverBlock block, b3StepContext* context );
void b3ApplyRestitution_MeshWide( b3SolverBlock block, b3StepContext* context );
void b3StoreImpulses_MeshWide( b3SolverBlock block, b3StepContext* context, int workerIndex );
int b3GetWideMeshConstraintByteCount( int simdWidth );
int b3GetWideMeshManifoldByteCount( int simdWidth );

void b3PrepareContacts_MeshWideW4( b3SolverBlock block, b3StepContext* context );
void b3WarmStartContacts_MeshWideW4( b3SolverBlock block, b3StepContext* context );
void b3PushContacts_MeshWideW4( b3SolverBlock block, b3StepContext* context );
void b3SolveContacts_MeshWideW4( b3SolverBlock block, b3StepContext* context );
void b3ApplyRestitution_MeshWideW4( b3SolverBlock block, b3StepContext* context );
void b3StoreImpulses_MeshWideW4( b3SolverBlock block, b3StepContext* context, int workerIndex );
int b3GetWideMeshConstraintByteCountW4( void );
int b3GetWideMeshManifoldByteCountW4( void );

void b3PrepareContacts_MeshWideW8( b3SolverBlock block, b3StepContext* context );
void b3WarmStartContacts_MeshWideW8( b3SolverBlock block, b3StepContext* context );
void b3PushContacts_MeshWideW8( b3SolverBlock block, b3StepContext* context );
void b3SolveContacts_MeshWideW8( b3SolverBlock block, b3StepContext* context );
void b3ApplyRestitution_MeshWideW8( b3SolverBlock block, b3StepContext* context );
void b3StoreImpulses_MeshWideW8( b3SolverBlock block, b3StepContext* context, int workerIndex );
int b3GetWideMeshConstraintByteCountW8( void );
int b3GetWideMeshManifoldByteCountW8( void );

// KERN: soft contact (contact_solver.c)
typedef struct b3KernSoftPoint
{
	b3Vec3 rA, rB;
	b3Vec3 edge[4];
	float k[4], aref[4], speed[4], impulse[4];
	double j[4][6], g[4];
	bool active[4];
	float softness; // R
	float total;
	int rows;
	struct b3ManifoldPoint* mp;
} b3KernSoftPoint;

typedef struct b3KernSoftContact
{
	int indexA, indexB;
	float mA, mB;
	b3Matrix3 iA, iB;
	int first, count;
	int state;	// the one moving body's state when the other body does not move, else B3_NULL_INDEX
	float side; // +1: that body is B
} b3KernSoftContact;

typedef struct b3KernSoft
{
	b3KernSoftContact* contacts;
	b3KernSoftPoint* points;
	int contactCount, pointCount;
} b3KernSoft;

int b3KernSoftBodyCount( b3StepContext* context );
int b3KernSoftBody( b3StepContext* context, int index, float* invMass, b3Matrix3* invI );
void b3KernSoftFold( b3StepContext* context, int state, double* work, double* rhs );
bool b3KernSoftCheck( b3StepContext* context, int state, const double* dv );
void b3KernSoftCommit( b3StepContext* context, int state, const double* dv );
void b3KernRecordSoftContacts( b3StepContext* context );

