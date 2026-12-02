// SPDX-FileCopyrightText: 2025 Erin Catto
// SPDX-License-Identifier: MIT

#include "contact_solver.h"

#include "joint.h"  // KERN: soft contact
#include <math.h>
#include <string.h>

#include "body.h"
#include "constraint_graph.h"
#include "contact.h"
#include "core.h"
#include "math_internal.h"
#include "physics_world.h"
#include "platform.h"
#include "simd.h"
#include "solver_set.h"

#if B3_ENABLE_VALIDATION
#include "shape.h"
#endif

// contact separation for sub-stepping
// s = s0 + dot(cB + rB - cA - rA, normal)
// normal is held constant
// body positions c can translation and anchors r can rotate
// s(t) = s0 + dot(cB(t) + rB(t) - cA(t) - rA(t), normal)
// s(t) = s0 + dot(cB0 + dpB + rot(dqB, rB0) - cA0 - dpA - rot(dqA, rA0), normal)
// s(t) = s0 + dot(cB0 - cA0, normal) + dot(dpB - dpA + rot(dqB, rB0) - rot(dqA, rA0), normal)
// s_base = s0 + dot(cB0 - cA0, normal)

// Prepare overflow constraints
void b3PrepareContacts_Overflow( b3StepContext* context )
{
	b3TracyCZoneNC( prepare_contact, "Prepare Contact", b3_colorYellow, true );

	b3World* world = context->world;
	b3BodySim* bodySims = context->sims;
	b3BodyState* states = context->states;

	float warmStartScale = world->enableWarmStarting ? 1.0f : 0.0f;
	bool anyRestitution = false;

	// Used for friction center weighting.
	float invTau = 1.0f / B3_SPECULATIVE_DISTANCE;

	b3GraphColor* overflow = world->constraintGraph.colors + B3_OVERFLOW_INDEX;
	b3ManifoldConstraint* manifoldBase = overflow->manifoldConstraints;
	b3ContactConstraint* base = overflow->contactConstraints;
	b3ContactSpec* specs = overflow->contacts.data;
	int contactCount = overflow->contacts.count;

	for ( int index = 0; index < contactCount; ++index )
	{
		b3ContactConstraint* contactConstraint = base + index;

		int contactId = specs[index].contactId;
		b3Contact* contact = b3Array_Get( world->contacts, contactId );
		B3_ASSERT( contact->contactId == contactId );

		int indexA = b3DecodeAwakeIndex( contact->encodedBodySimA );
		int indexB = b3DecodeAwakeIndex( contact->encodedBodySimB );

		b3PrepareRecycledContact( contact, bodySims, context->staticSims );

#if B3_ENABLE_VALIDATION
		{
			b3Body* bodyA = b3Array_Get( world->bodies, contact->edges[0].bodyId );
			b3Body* bodyB = b3Array_Get( world->bodies, contact->edges[1].bodyId );
			B3_ASSERT( contact->encodedBodySimA == b3EncodeBodySimIndex( bodyA ) );
			B3_ASSERT( contact->encodedBodySimB == b3EncodeBodySimIndex( bodyB ) );
		}
#endif

		uint32_t simFlags = 0;

		// Body A data
		float mA;
		b3Matrix3 iA;

		if ( indexA == B3_NULL_INDEX )
		{
			mA = 0.0f;
			iA = b3Mat3_zero;
		}
		else
		{
			b3BodySim* simA = bodySims + indexA;
			mA = simA->invMass;
			iA = simA->invInertiaWorld;
			simFlags |= simA->flags;
		}

		// Body B data
		float mB;
		b3Matrix3 iB;

		if ( indexB == B3_NULL_INDEX )
		{
			mB = 0.0f;
			iB = b3Mat3_zero;
		}
		else
		{
			b3BodySim* simB = bodySims + indexB;
			mB = simB->invMass;
			iB = simB->invInertiaWorld;
			simFlags |= simB->flags;
		}

		// When a body has a TOI event, we make the contact rigid by putting it slightly into the speculative band.
		float separationFloor = ( simFlags & b3_hadTimeOfImpact ) != 0 ? B3_TOI_RIGID_SEPARATION : -FLT_MAX;

		int manifoldCount = contact->manifoldCount;
		contactConstraint->contact = contact;
		contactConstraint->manifoldCount = contact->softMass > 0.0f ? 0 : manifoldCount;  // KERN: soft contact - not solved here
		contactConstraint->indexA = indexA;
		contactConstraint->indexB = indexB;
		contactConstraint->invIA = iA;
		contactConstraint->invMassA = mA;
		contactConstraint->invIB = iB;
		contactConstraint->invMassB = mB;
		contactConstraint->rollingMass = b3InvertMatrix( b3AddMM( iA, iB ) );
		contactConstraint->softness =
			( contact->flags & b3_contactStaticFlag ) != 0 ? context->staticSoftness : context->contactSoftness;
		contactConstraint->friction = contact->friction;
		contactConstraint->restitution = contact->restitution;
		contactConstraint->rollingResistance = contact->rollingResistance;
		{
			// KERN: compliance (b3Shape_SetCompliance)
			float stiffness = contact->contactStiffness;
			float sigma = context->h * ( contact->contactDamping + context->h * stiffness ) + contact->contactMass;
			contactConstraint->complianceSigma = stiffness > 0.0f ? sigma : 0.0f;
			contactConstraint->complianceBiasRate = stiffness > 0.0f ? context->h * stiffness / sigma : 0.0f;
			contactConstraint->complianceMemory = stiffness > 0.0f ? contact->contactMass / sigma : 0.0f;
			contactConstraint->slipDamping = contact->slipDamping;
		}

		// Only sample contact point normal velocity if needed.
		bool haveRestitution = contact->restitution > 0.0f;
		bool hitEvents = ( contact->flags & b3_simEnableHitEvent ) != 0;
		bool sampleVelocity = haveRestitution || hitEvents || contactConstraint->complianceMemory > 0.0f;  // KERN: compliance
		anyRestitution = anyRestitution || haveRestitution;

		b3Vec3 vA = b3Vec3_zero;
		b3Vec3 wA = b3Vec3_zero;
		b3Vec3 vB = b3Vec3_zero;
		b3Vec3 wB = b3Vec3_zero;

		if ( sampleVelocity )
		{
			if ( indexA != B3_NULL_INDEX )
			{
				vA = states[indexA].linearVelocity;
				wA = states[indexA].angularVelocity;
			}

			if ( indexB != B3_NULL_INDEX )
			{
				vB = states[indexB].linearVelocity;
				wB = states[indexB].angularVelocity;
			}
		}

		b3ManifoldConstraint* manifoldConstraints = manifoldBase + specs[index].manifoldStart;
		contactConstraint->constraints = manifoldConstraints;

		b3Manifold* manifolds = contact->manifolds;
		for ( int manifoldIndex = 0; manifoldIndex < manifoldCount; ++manifoldIndex )
		{
			b3Manifold* manifold = manifolds + manifoldIndex;
			b3ManifoldConstraint* constraint = manifoldConstraints + manifoldIndex;
			int pointCount = manifold->pointCount;
			b3Vec3 normal = manifold->normal;
			b3Vec3 tangent1 = b3Perp( normal );
			b3Vec3 tangent2 = b3Cross( tangent1, normal );

			constraint->pointCount = pointCount;
			constraint->normal = normal;
			constraint->tangent1 = tangent1;
			constraint->tangent2 = tangent2;

			// Stiffer for static contacts to avoid bodies getting pushed through the ground
			constraint->tangentVelocity1 = b3Dot( contact->tangentVelocity, constraint->tangent1 );
			constraint->tangentVelocity2 = b3Dot( contact->tangentVelocity, constraint->tangent2 );

			b3Vec3 centerA = b3Vec3_zero;
			b3Vec3 centerB = b3Vec3_zero;
			float totalFrictionWeight = 0.0f;

			for ( int pointIndex = 0; pointIndex < pointCount; ++pointIndex )
			{
				b3ManifoldConstraintPoint* cp = constraint->points + pointIndex;

				// Copy data from manifold point
				b3ManifoldPoint* mp = manifold->points + pointIndex;
				cp->rA = mp->anchorA;
				cp->rB = mp->anchorB;

				float s = mp->separation;
				if ( s > B3_TOI_RIGID_SEPARATION_LIMIT )
				{
					s = b3MaxFloat( s, separationFloor );
				}

				cp->baseSeparation = s - b3Dot( b3Sub( cp->rB, cp->rA ), normal );
				cp->normalImpulse = warmStartScale * mp->normalImpulse;
				cp->totalNormalImpulse = 0.0f;
				cp->restitutionImpulse = 0.0f;

				b3Vec3 rA = cp->rA;
				b3Vec3 rB = cp->rB;

				b3Vec3 rnA = b3Cross( rA, normal );
				b3Vec3 rnB = b3Cross( rB, normal );
				float kNormal = mA + mB + b3Dot( rnA, b3MulMV( iA, rnA ) ) + b3Dot( rnB, b3MulMV( iB, rnB ) );
				cp->normalMass = kNormal > 0.0f ? 1.0f / kNormal : 0.0f;

				// Only compute the normal velocity terms if needed.
				if ( sampleVelocity )
				{
					b3Vec3 vrA = b3Add( vA, b3Cross( wA, rA ) );
					b3Vec3 vrB = b3Add( vB, b3Cross( wB, rB ) );
					float vn = b3Dot( normal, b3Sub( vrB, vrA ) );

					cp->relativeVelocity = vn;
					cp->kernSpeed = vn;  // KERN: compliance
					mp->normalVelocity = hitEvents ? vn : 0.0f;
				}
				else
				{
					cp->relativeVelocity = 0.0f;
					cp->kernSpeed = 0.0f;
					mp->normalVelocity = 0.0f;
				}

				// C0 friction center decay. Needed to prevent spinning top drift (GyroscopicPrecession sample).
				// Contacts with separation greater than twice the speculative distance only matter for CCD and
				// should not contribute to the friction center. They are not important for jitter reduction. Closer
				// points may begin to touch on and off, so the friction center needs to move smoothly.
				// Epsilon to avoid a branch below (or divide by zero). Small enough to get washed out normally.
				// 
				// Dirk suggested to weight the points by their normal impulse. This would use the total impulse from
				// the previous time step. I suspect this could jump around if the active point set jitters, leading
				// to a limit cycle.
				float weight = b3ClampFloat( 2.0f - s * invTau, B3_MIN_FRICTION_WEIGHT, 1.0f );
				centerA = b3MulAdd( centerA, weight, rA );
				centerB = b3MulAdd( centerB, weight, rB );
				totalFrictionWeight += weight;
			}

			float invWeight = 1.0f / totalFrictionWeight;
			centerA = b3MulSV( invWeight, centerA );
			centerB = b3MulSV( invWeight, centerB );
			constraint->centerA = centerA;
			constraint->centerB = centerB;

			for ( int pointIndex = 0; pointIndex < pointCount; ++pointIndex )
			{
				b3ManifoldConstraintPoint* cp = constraint->points + pointIndex;
				cp->leverArm = b3Distance( cp->rA, centerA );
			}

			b3Vec3 rtA1 = b3Cross( centerA, tangent1 );
			b3Vec3 rtA2 = b3Cross( centerA, tangent2 );
			b3Vec3 rtB1 = b3Cross( centerB, tangent1 );
			b3Vec3 rtB2 = b3Cross( centerB, tangent2 );

			{
				b3Matrix2 k;
				k.cx.x = mA + mB + b3Dot( rtA1, b3MulMV( iA, rtA1 ) ) + b3Dot( rtB1, b3MulMV( iB, rtB1 ) );
				k.cy.y = mA + mB + b3Dot( rtA2, b3MulMV( iA, rtA2 ) ) + b3Dot( rtB2, b3MulMV( iB, rtB2 ) );
				k.cx.y = k.cy.x = b3Dot( rtA1, b3MulMV( iA, rtA2 ) ) + b3Dot( rtB1, b3MulMV( iB, rtB2 ) );

				constraint->tangentMass = b3Invert2( k );
				constraint->tangentK = k;  // KERN: compliance
				constraint->frictionImpulse.x = warmStartScale * b3Dot( manifold->frictionImpulse, tangent1 );
				constraint->frictionImpulse.y = warmStartScale * b3Dot( manifold->frictionImpulse, tangent2 );
			}

			{
				float k = b3Dot( normal, b3MulMV( b3AddMM( iA, iB ), normal ) );
				constraint->twistMass = k > 0.0f ? 1.0f / k : 0.0f;
				constraint->twistK = k;  // KERN: compliance
				constraint->twistImpulse = warmStartScale * manifold->twistImpulse;
			}

			{
				constraint->rollingImpulse = b3MulSV( warmStartScale, manifold->rollingImpulse );
			}
		}
	}

	if ( anyRestitution )
	{
		b3AtomicStoreInt( &context->anyRestitution, 1 );
	}

	b3TracyCZoneEnd( prepare_contact );
}

void b3WarmStartContacts_Overflow( b3StepContext* context )
{
	b3World* world = context->world;
	b3GraphColor* color = world->constraintGraph.colors + B3_OVERFLOW_INDEX;
	b3SolverSet* awakeSet = b3GetSolverSet( world, b3_awakeSet );
	b3BodyState* states = awakeSet->bodyStates.data;
	b3ContactConstraint* constraints = color->contactConstraints;

	// This is a dummy state to represent a static body because static bodies don't have a solver body.
	b3BodyState dummyState = b3_identityBodyState;

	int contactCount = color->contacts.count;

	for ( int constraintIndex = 0; constraintIndex < contactCount; ++constraintIndex )
	{
		const b3ContactConstraint* contactConstraint = constraints + constraintIndex;

		b3Vec3 linearImpulse = b3Vec3_zero;
		b3Vec3 angularImpulseA = b3Vec3_zero;
		b3Vec3 angularImpulseB = b3Vec3_zero;

		int manifoldCount = contactConstraint->manifoldCount;
		for ( int manifoldIndex = 0; manifoldIndex < manifoldCount; ++manifoldIndex )
		{
			b3ManifoldConstraint* constraint = contactConstraint->constraints + manifoldIndex;

			// Normal impulses
			b3Vec3 normal = constraint->normal;
			float totalNormalImpulse = 0.0f;
			b3Vec3 momentA = b3Vec3_zero;
			b3Vec3 momentB = b3Vec3_zero;

			int pointCount = constraint->pointCount;
			for ( int j = 0; j < pointCount; ++j )
			{
				const b3ManifoldConstraintPoint* cp = constraint->points + j;

				// fixed anchors
				totalNormalImpulse += cp->normalImpulse;
				momentA = b3MulAdd( momentA, cp->normalImpulse, cp->rA );
				momentB = b3MulAdd( momentB, cp->normalImpulse, cp->rB );
			}

			// Central friction
			b3Vec3 frictionImpulse = b3MulSV( constraint->frictionImpulse.x, constraint->tangent1 );
			frictionImpulse = b3MulAdd( frictionImpulse, constraint->frictionImpulse.y, constraint->tangent2 );

			linearImpulse = b3Add( linearImpulse, b3MulAdd( frictionImpulse, totalNormalImpulse, normal ) );

			// Central twist friction
			b3Vec3 twistImpulse = b3MulSV( constraint->twistImpulse, normal );

			b3Vec3 angularA =
				b3Add( b3Add( b3Cross( momentA, normal ), b3Cross( constraint->centerA, frictionImpulse ) ), twistImpulse );
			b3Vec3 angularB =
				b3Add( b3Add( b3Cross( momentB, normal ), b3Cross( constraint->centerB, frictionImpulse ) ), twistImpulse );

			// Rolling resistance
			angularImpulseA = b3Add( angularImpulseA, b3Add( angularA, constraint->rollingImpulse ) );
			angularImpulseB = b3Add( angularImpulseB, b3Add( angularB, constraint->rollingImpulse ) );
		}

		int indexA = contactConstraint->indexA;
		int indexB = contactConstraint->indexB;

		b3BodyState* stateA = indexA == B3_NULL_INDEX ? &dummyState : states + indexA;
		b3BodyState* stateB = indexB == B3_NULL_INDEX ? &dummyState : states + indexB;

		if ( stateA->flags & b3_dynamicFlag )
		{
			stateA->linearVelocity = b3MulSub( stateA->linearVelocity, contactConstraint->invMassA, linearImpulse );
			stateA->angularVelocity = b3Sub( stateA->angularVelocity, b3MulMV( contactConstraint->invIA, angularImpulseA ) );
		}

		if ( stateB->flags & b3_dynamicFlag )
		{
			stateB->linearVelocity = b3MulAdd( stateB->linearVelocity, contactConstraint->invMassB, linearImpulse );
			stateB->angularVelocity = b3Add( stateB->angularVelocity, b3MulMV( contactConstraint->invIB, angularImpulseB ) );
		}
	}
}

// Merged normal and friction loops. This is much more stable for the Jenga stack.
// Solve the non-penetration constraints with the soft bias. No friction and no restitution.
void b3PushContacts_Overflow( b3StepContext* context )
{
	b3World* world = context->world;
	b3GraphColor* color = world->constraintGraph.colors + B3_OVERFLOW_INDEX;
	b3ContactConstraint* contactConstraints = color->contactConstraints;
	b3BodyState* states = context->states;

	// This is a dummy state to represent a static body because static bodies have no solver body.
	b3BodyState dummyState = b3_identityBodyState;

	int contactCount = color->contacts.count;

	float inv_h = context->inv_h;
	const float contactSpeed = context->world->contactSpeed;

	for ( int i = 0; i < contactCount; ++i )
	{
		b3ContactConstraint* contactConstraint = contactConstraints + i;
		int manifoldCount = contactConstraint->manifoldCount;

		int indexA = contactConstraint->indexA;
		int indexB = contactConstraint->indexB;

		float mA = contactConstraint->invMassA;
		b3Matrix3 iA = contactConstraint->invIA;
		float mB = contactConstraint->invMassB;
		b3Matrix3 iB = contactConstraint->invIB;

		b3BodyState* stateA = indexA == B3_NULL_INDEX ? &dummyState : states + indexA;
		b3Vec3 vA = stateA->linearVelocity;
		b3Vec3 wA = stateA->angularVelocity;
		b3Quat dqA = stateA->deltaRotation;

		b3BodyState* stateB = indexB == B3_NULL_INDEX ? &dummyState : states + indexB;
		b3Vec3 vB = stateB->linearVelocity;
		b3Vec3 wB = stateB->angularVelocity;
		b3Quat dqB = stateB->deltaRotation;

		b3Vec3 dp = b3Sub( stateB->deltaPosition, stateA->deltaPosition );
		b3Softness softness = contactConstraint->softness;
		float complianceSigma = contactConstraint->complianceSigma;  // KERN: compliance

		for ( int j = 0; j < manifoldCount; ++j )
		{
			b3ManifoldConstraint* constraint = contactConstraint->constraints + j;

			int pointCount = constraint->pointCount;
			b3Vec3 normal = constraint->normal;

			for ( int pointIndex = 0; pointIndex < pointCount; ++pointIndex )
			{
				b3ManifoldConstraintPoint* cp = constraint->points + pointIndex;

				// Fixed anchor points for applying impulses
				b3Vec3 rA = cp->rA;
				b3Vec3 rB = cp->rB;

				// compute current separation
				// this is subject to round-off error if the anchor is far from the body center of mass
				b3Vec3 ds = b3Add( dp, b3Sub( b3RotateVector( dqB, rB ), b3RotateVector( dqA, rA ) ) );
				float s = b3Dot( ds, normal ) + cp->baseSeparation;

				float velocityBias;
				float massScale;
				float impulseScale;
				if ( s > 0.0f )
				{
					// speculative bias is positive
					velocityBias = s * inv_h;
					massScale = 1.0f;
					impulseScale = 0.0f;
				}
				else if ( complianceSigma > 0.0f )
				{
					// KERN: compliance - the point's own spring and damper instead of the world's softness
					b3Softness point = b3KernPointSoftness( complianceSigma, contactConstraint->complianceBiasRate, cp->normalMass );
					velocityBias = b3MaxFloat( point.massScale * point.biasRate * s, -contactSpeed ) -
								   point.massScale * contactConstraint->complianceMemory * cp->kernSpeed;
					massScale = point.massScale;
					impulseScale = point.impulseScale;
				}
				else
				{
					// overlap bias is negative
					velocityBias = b3MaxFloat( softness.massScale * softness.biasRate * s, -contactSpeed );
					massScale = softness.massScale;
					impulseScale = softness.impulseScale;
				}

				// relative normal velocity at contact
				b3Vec3 vrA = b3Add( vA, b3Cross( wA, rA ) );
				b3Vec3 vrB = b3Add( vB, b3Cross( wB, rB ) );
				float vn = b3Dot( b3Sub( vrB, vrA ), normal );

				// incremental normal impulse
				float deltaImpulse = -cp->normalMass * ( massScale * vn + velocityBias ) - impulseScale * cp->normalImpulse;

				// clamp the accumulated impulse
				float newImpulse = b3MaxFloat( cp->normalImpulse + deltaImpulse, 0.0f );
				deltaImpulse = newImpulse - cp->normalImpulse;
				cp->normalImpulse = newImpulse;

				// apply normal impulse
				b3Vec3 P = b3MulSV( deltaImpulse, normal );
				vA = b3MulSub( vA, mA, P );
				wA = b3Sub( wA, b3MulMV( iA, b3Cross( rA, P ) ) );

				vB = b3MulAdd( vB, mB, P );
				wB = b3Add( wB, b3MulMV( iB, b3Cross( rB, P ) ) );
			}
		}

		if ( stateA->flags & b3_dynamicFlag )
		{
			stateA->linearVelocity = vA;
			stateA->angularVelocity = wA;
		}

		if ( stateB->flags & b3_dynamicFlag )
		{
			stateB->linearVelocity = vB;
			stateB->angularVelocity = wB;
		}
	}
}

// Solve contacts: normal, friction and rolling resistance.
void b3SolveContacts_Overflow( b3StepContext* context )
{
	b3World* world = context->world;
	b3GraphColor* color = world->constraintGraph.colors + B3_OVERFLOW_INDEX;
	b3ContactConstraint* contactConstraints = color->contactConstraints;
	b3BodyState* states = context->states;

	// This is a dummy state to represent a static body because static bodies have no solver body.
	b3BodyState dummyState = b3_identityBodyState;

	int contactCount = color->contacts.count;

	float inv_h = context->inv_h;

	for ( int i = 0; i < contactCount; ++i )
	{
		b3ContactConstraint* contactConstraint = contactConstraints + i;
		int manifoldCount = contactConstraint->manifoldCount;

		int indexA = contactConstraint->indexA;
		int indexB = contactConstraint->indexB;

		float mA = contactConstraint->invMassA;
		b3Matrix3 iA = contactConstraint->invIA;
		float mB = contactConstraint->invMassB;
		b3Matrix3 iB = contactConstraint->invIB;

		b3BodyState* stateA = indexA == B3_NULL_INDEX ? &dummyState : states + indexA;
		b3Vec3 vA = stateA->linearVelocity;
		b3Vec3 wA = stateA->angularVelocity;
		b3Quat dqA = stateA->deltaRotation;

		b3BodyState* stateB = indexB == B3_NULL_INDEX ? &dummyState : states + indexB;
		b3Vec3 vB = stateB->linearVelocity;
		b3Vec3 wB = stateB->angularVelocity;
		b3Quat dqB = stateB->deltaRotation;

		b3Vec3 dp = b3Sub( stateB->deltaPosition, stateA->deltaPosition );
		float friction = contactConstraint->friction;
		float rollingResistance = contactConstraint->rollingResistance;
		// KERN: compliance
		float complianceSigma = contactConstraint->complianceSigma;
		float slipDamping = contactConstraint->slipDamping;
		const float contactSpeed = context->world->contactSpeed;

		for ( int j = 0; j < manifoldCount; ++j )
		{
			b3ManifoldConstraint* constraint = contactConstraint->constraints + j;

			int pointCount = constraint->pointCount;
			b3Vec3 normal = constraint->normal;

			float totalNormalImpulse = 0.0f;
			float totalTwistLimit = 0.0f;
			// KERN: compliance - the points that carry load: how many, and their levers about the friction centre, squared
			float loadedPoints = 0.0f;
			float loadedLeverSquared = 0.0f;

			for ( int pointIndex = 0; pointIndex < pointCount; ++pointIndex )
			{
				b3ManifoldConstraintPoint* cp = constraint->points + pointIndex;

				// Fixed anchor points for applying impulses
				b3Vec3 rA = cp->rA;
				b3Vec3 rB = cp->rB;

				// compute current separation
				// this is subject to round-off error if the anchor is far from the body center of mass
				b3Vec3 ds = b3Add( dp, b3Sub( b3RotateVector( dqB, rB ), b3RotateVector( dqA, rA ) ) );
				float s = b3Dot( ds, normal ) + cp->baseSeparation;

				// speculative bias, zero when overlapped
				float velocityBias = s > 0.0f ? s * inv_h : 0.0f;

				// relative normal velocity at contact
				b3Vec3 vrA = b3Add( vA, b3Cross( wA, rA ) );
				b3Vec3 vrB = b3Add( vB, b3Cross( wB, rB ) );
				float vn = b3Dot( b3Sub( vrB, vrA ), normal );

				// incremental normal impulse
				float deltaImpulse = -cp->normalMass * ( vn + velocityBias );
				if ( complianceSigma > 0.0f && s <= 0.0f )
				{
					// KERN: compliance - a spring is a force, not a correction of the position: it acts in this pass too
					b3Softness point = b3KernPointSoftness( complianceSigma, contactConstraint->complianceBiasRate, cp->normalMass );
					float springBias = b3MaxFloat( point.massScale * point.biasRate * s, -contactSpeed ) -
									   point.massScale * contactConstraint->complianceMemory * cp->kernSpeed;
					deltaImpulse = -cp->normalMass * ( point.massScale * vn + springBias ) - point.impulseScale * cp->normalImpulse;
				}

				// clamp the accumulated impulse
				float newImpulse = b3MaxFloat( cp->normalImpulse + deltaImpulse, 0.0f );
				deltaImpulse = newImpulse - cp->normalImpulse;
				cp->normalImpulse = newImpulse;
				cp->totalNormalImpulse += newImpulse;
				totalNormalImpulse += newImpulse;
				totalTwistLimit += cp->leverArm * newImpulse;
				if ( newImpulse > 0.0f )
				{
					loadedPoints += 1.0f;
					loadedLeverSquared += cp->leverArm * cp->leverArm;
				}
				// KERN: compliance - the speed this sub-step leaves the point with
				cp->kernSpeed = cp->normalMass > 0.0f ? vn + deltaImpulse / cp->normalMass : vn;

				// apply normal impulse
				b3Vec3 P = b3MulSV( deltaImpulse, normal );
				vA = b3MulSub( vA, mA, P );
				wA = b3Sub( wA, b3MulMV( iA, b3Cross( rA, P ) ) );

				vB = b3MulAdd( vB, mB, P );
				wB = b3Add( wB, b3MulMV( iB, b3Cross( rB, P ) ) );
			}

			// Central twist friction
			{
				float twistSpeed = b3Dot( constraint->normal, b3Sub( wB, wA ) );
				float maxImpulse = friction * totalTwistLimit;
				float deltaImpulse = -constraint->twistMass * twistSpeed;
				float oldImpulse = constraint->twistImpulse;
				if ( slipDamping > 0.0f && loadedLeverSquared > 0.0f )
				{
					// KERN: compliance - the loaded points' dampers about the friction centre: a damper c in a row of
					// inverse mass k is the soft row ( k + gamma ) lambda = -( speed + gamma * lambda so far ), gamma = 1 / ( h c )
					float gamma = inv_h / ( slipDamping * loadedLeverSquared );
					deltaImpulse = -( twistSpeed + gamma * oldImpulse ) / ( constraint->twistK + gamma );
				}
				constraint->twistImpulse = b3ClampFloat( oldImpulse + deltaImpulse, -maxImpulse, maxImpulse );
				deltaImpulse = constraint->twistImpulse - oldImpulse;

				wA = b3Sub( wA, b3MulMV( iA, b3MulSV( deltaImpulse, constraint->normal ) ) );
				wB = b3Add( wB, b3MulMV( iB, b3MulSV( deltaImpulse, constraint->normal ) ) );
			}

			// Rolling resistance
			if ( rollingResistance > 0.0f )
			{
				b3Vec3 deltaImpulse = b3Neg( b3MulMV( contactConstraint->rollingMass, b3Sub( wB, wA ) ) );
				b3Vec3 oldImpulse = constraint->rollingImpulse;
				constraint->rollingImpulse = b3Add( oldImpulse, deltaImpulse );

				float maxImpulse = rollingResistance * totalNormalImpulse;
				float magSqr = b3Dot( constraint->rollingImpulse, constraint->rollingImpulse );
				// KERN: units - no absolute epsilon (an impulse, squared), as in the wide solver
				if ( magSqr > maxImpulse * maxImpulse )
				{
					constraint->rollingImpulse = b3MulSV( maxImpulse / sqrtf( magSqr ), constraint->rollingImpulse );
				}

				deltaImpulse = b3Sub( constraint->rollingImpulse, oldImpulse );

				wA = b3Sub( wA, b3MulMV( iA, deltaImpulse ) );
				wB = b3Add( wB, b3MulMV( iB, deltaImpulse ) );
			}

			// Central friction
			{
				b3Vec3 tangent1 = constraint->tangent1;
				b3Vec3 tangent2 = constraint->tangent2;

				// Fixed anchor points for applying impulses
				b3Vec3 rA = constraint->centerA;
				b3Vec3 rB = constraint->centerB;

				// Relative tangent velocity at contact
				b3Vec3 vrA = b3Add( vA, b3Cross( wA, rA ) );
				b3Vec3 vrB = b3Add( vB, b3Cross( wB, rB ) );
				b3Vec3 vr = b3Sub( vrB, vrA );
				b3Vec2 vt = {
					b3Dot( vr, tangent1 ) - constraint->tangentVelocity1,
					b3Dot( vr, tangent2 ) - constraint->tangentVelocity2,
				};

				// Incremental tangent impulse
				b3Vec2 tm = b3MulMV2( constraint->tangentMass, vt );
				if ( slipDamping > 0.0f )
				{
					// KERN: compliance - the loaded points' dampers side by side (see the twist row)
					float gamma = inv_h / ( slipDamping * b3MaxFloat( loadedPoints, 1.0f ) );
					b3Matrix2 k = constraint->tangentK;
					k.cx.x += gamma;
					k.cy.y += gamma;
					b3Vec2 soft = { vt.x + gamma * constraint->frictionImpulse.x, vt.y + gamma * constraint->frictionImpulse.y };
					tm = b3MulMV2( b3Invert2( k ), soft );
				}
				b3Vec2 deltaImpulse = { -tm.x, -tm.y };
				b3Vec2 newImpulse = {
					constraint->frictionImpulse.x + deltaImpulse.x,
					constraint->frictionImpulse.y + deltaImpulse.y,
				};

				float maxImpulse = friction * totalNormalImpulse;

				// Clamp the accumulated impulse
				float lengthSquared = b3Dot2( newImpulse, newImpulse );
				if ( lengthSquared > maxImpulse * maxImpulse )
				{
					float scale = maxImpulse / sqrtf( lengthSquared );
					newImpulse.x *= scale;
					newImpulse.y *= scale;
				}
				deltaImpulse = b3Sub2( newImpulse, constraint->frictionImpulse );
				constraint->frictionImpulse = newImpulse;

				// Apply delta impulse
				b3Vec3 P = b3Blend2( deltaImpulse.x, tangent1, deltaImpulse.y, tangent2 );
				vA = b3MulSub( vA, mA, P );
				wA = b3Sub( wA, b3MulMV( iA, b3Cross( rA, P ) ) );
				vB = b3MulAdd( vB, mB, P );
				wB = b3Add( wB, b3MulMV( iB, b3Cross( rB, P ) ) );
			}
		}

		if ( stateA->flags & b3_dynamicFlag )
		{
			stateA->linearVelocity = vA;
			stateA->angularVelocity = wA;
		}

		if ( stateB->flags & b3_dynamicFlag )
		{
			stateB->linearVelocity = vB;
			stateB->angularVelocity = wB;
		}
	}
}

void b3ApplyRestitution_Overflow( b3StepContext* context )
{
	b3TracyCZoneNC( restitution_overflow, "Restitution Overflow", b3_colorViolet, true );

	b3World* world = context->world;
	b3GraphColor* color = world->constraintGraph.colors + B3_OVERFLOW_INDEX;
	b3ContactConstraint* contactConstraints = color->contactConstraints;
	b3BodyState* states = context->states;

	float threshold = world->restitutionThreshold;
	float inv_h = context->inv_h;
	bool propagate = world->enableRestitutionPropagation;

	b3BodyState dummyState = b3_identityBodyState;

	int contactCount = color->contacts.count;

	for ( int i = 0; i < contactCount; ++i )
	{
		b3ContactConstraint* contactConstraint = contactConstraints + i;
		float restitution = contactConstraint->restitution;
		if ( propagate == false && restitution == 0.0f )
		{
			continue;
		}

		int manifoldCount = contactConstraint->manifoldCount;

		int indexA = contactConstraint->indexA;
		int indexB = contactConstraint->indexB;

		float mA = contactConstraint->invMassA;
		b3Matrix3 iA = contactConstraint->invIA;
		float mB = contactConstraint->invMassB;
		b3Matrix3 iB = contactConstraint->invIB;

		b3BodyState* stateA = indexA == B3_NULL_INDEX ? &dummyState : states + indexA;
		b3Vec3 vA = stateA->linearVelocity;
		b3Vec3 wA = stateA->angularVelocity;
		b3Quat dqA = stateA->deltaRotation;

		b3BodyState* stateB = indexB == B3_NULL_INDEX ? &dummyState : states + indexB;
		b3Vec3 vB = stateB->linearVelocity;
		b3Vec3 wB = stateB->angularVelocity;
		b3Quat dqB = stateB->deltaRotation;

		b3Vec3 dp = b3Sub( stateB->deltaPosition, stateA->deltaPosition );

		for ( int j = 0; j < manifoldCount; ++j )
		{
			b3ManifoldConstraint* constraint = contactConstraint->constraints + j;

			int pointCount = constraint->pointCount;
			b3Vec3 normal = constraint->normal;

			for ( int pointIndex = 0; pointIndex < pointCount; ++pointIndex )
			{
				b3ManifoldConstraintPoint* cp = constraint->points + pointIndex;

				b3Vec3 rA = cp->rA;
				b3Vec3 rB = cp->rB;

				// The total normal impulse is 0 for speculative points.
				float compressionImpulse = cp->totalNormalImpulse - cp->restitutionImpulse;
				bool armed = restitution > 0.0f && cp->relativeVelocity < -threshold && compressionImpulse > 0.0f;

				float velocityBias;
				if ( armed )
				{
					velocityBias = restitution * cp->relativeVelocity;
				}
				else
				{
					b3Vec3 ds = b3Add( dp, b3Sub( b3RotateVector( dqB, rB ), b3RotateVector( dqA, rA ) ) );
					float s = b3Dot( ds, normal ) + cp->baseSeparation;

					velocityBias = s > 0.0f ? s * inv_h : 0.0f;
				}

				b3Vec3 vrA = b3Add( vA, b3Cross( wA, rA ) );
				b3Vec3 vrB = b3Add( vB, b3Cross( wB, rB ) );
				float vn = b3Dot( b3Sub( vrB, vrA ), normal );

				float impulse = -cp->normalMass * ( vn + velocityBias );

				float newImpulse = b3MaxFloat( cp->normalImpulse + impulse, 0.0f );
				impulse = newImpulse - cp->normalImpulse;

				float approachImpulse = b3MinFloat( b3MaxFloat( -cp->normalMass * vn, 0.0f ), b3MaxFloat( impulse, 0.0f ) );

				if ( armed )
				{
					// Poisson kinetic restitution guarantees no energy gain.
					float allowance = restitution * ( compressionImpulse + approachImpulse ) - cp->restitutionImpulse;
					impulse = b3MinFloat( impulse, approachImpulse + b3MaxFloat( allowance, 0.0f ) );
				}

				cp->normalImpulse += impulse;
				cp->restitutionImpulse += impulse - approachImpulse;
				cp->totalNormalImpulse += impulse;

				b3Vec3 P = b3MulSV( impulse, normal );
				vA = b3MulSub( vA, mA, P );
				wA = b3Sub( wA, b3MulMV( iA, b3Cross( rA, P ) ) );

				vB = b3MulAdd( vB, mB, P );
				wB = b3Add( wB, b3MulMV( iB, b3Cross( rB, P ) ) );
			}
		}

		if ( stateA->flags & b3_dynamicFlag )
		{
			stateA->linearVelocity = vA;
			stateA->angularVelocity = wA;
		}

		if ( stateB->flags & b3_dynamicFlag )
		{
			stateB->linearVelocity = vB;
			stateB->angularVelocity = wB;
		}
	}

	b3TracyCZoneEnd( restitution_overflow );
}

void b3StoreImpulses_Overflow( b3StepContext* context )
{
	b3World* world = context->world;

	b3GraphColor* overflow = world->constraintGraph.colors + B3_OVERFLOW_INDEX;
	b3ContactConstraint* base = overflow->contactConstraints;
	int contactCount = overflow->contacts.count;

	b3TaskContext* taskContext = world->taskContexts.data;
	b3BitSet* hitEventBitSet = &taskContext->hitEventBitSet;
	bool hasHitEvents = taskContext->hasHitEvents;
	float negHitThreshold = -world->hitEventThreshold;

	for ( int index = 0; index < contactCount; ++index )
	{
		b3ContactConstraint* contactConstraint = base + index;

		// Having this contact pointer simplifies impulse storage
		b3Contact* contact = contactConstraint->contact;
		B3_ASSERT( contact != NULL );

		B3_VALIDATE( contact->contactId == overflow->contacts.data[index].contactId );

		int manifoldCount = contactConstraint->manifoldCount;
		B3_ASSERT( manifoldCount == contact->manifoldCount );

		bool checkHitEvents = ( contact->flags & b3_simEnableHitEvent ) != 0;
		bool flagged = false;

		b3Manifold* manifolds = contact->manifolds;
		for ( int manifoldIndex = 0; manifoldIndex < manifoldCount; ++manifoldIndex )
		{
			b3Manifold* manifold = manifolds + manifoldIndex;
			b3ManifoldConstraint* constraint = contactConstraint->constraints + manifoldIndex;
			manifold->twistImpulse = constraint->twistImpulse;
			manifold->frictionImpulse = b3Blend2( constraint->frictionImpulse.x, constraint->tangent1,
												  constraint->frictionImpulse.y, constraint->tangent2 );
			manifold->rollingImpulse = constraint->rollingImpulse;

			int count = constraint->pointCount;
			B3_ASSERT( count == manifold->pointCount );
			for ( int pointIndex = 0; pointIndex < count; ++pointIndex )
			{
				b3ManifoldConstraintPoint* cp = constraint->points + pointIndex;
				b3ManifoldPoint* mp = manifold->points + pointIndex;
				mp->normalImpulse = cp->normalImpulse;
				mp->totalNormalImpulse = cp->totalNormalImpulse;

				if ( checkHitEvents && flagged == false && mp->normalVelocity < negHitThreshold &&
					 mp->totalNormalImpulse > 0.0f )
				{
					b3SetBit( hitEventBitSet, contact->contactId );
					hasHitEvents = true;
					flagged = true;
				}
			}
		}
	}

	taskContext->hasHitEvents = hasHitEvents;
}

void b3PrepareContacts_Convex( b3SolverBlock block, b3StepContext* context )
{
#if defined( B3_SIMD_HAS_WIDTH_8 )
	if ( context->world->simdWidth == 8 )
	{
		b3PrepareContacts_ConvexW8( block, context );
		return;
	}
#endif

	b3PrepareContacts_ConvexW4( block, context );
}

void b3WarmStartContacts_Convex( b3SolverBlock block, b3StepContext* context )
{
#if defined( B3_SIMD_HAS_WIDTH_8 )
	if ( context->world->simdWidth == 8 )
	{
		b3WarmStartContacts_ConvexW8( block, context );
		return;
	}
#endif

	b3WarmStartContacts_ConvexW4( block, context );
}

void b3PushContacts_Convex( b3SolverBlock block, b3StepContext* context )
{
#if defined( B3_SIMD_HAS_WIDTH_8 )
	if ( context->world->simdWidth == 8 )
	{
		b3PushContacts_ConvexW8( block, context );
		return;
	}
#endif

	b3PushContacts_ConvexW4( block, context );
}

void b3SolveContacts_Convex( b3SolverBlock block, b3StepContext* context )
{
#if defined( B3_SIMD_HAS_WIDTH_8 )
	if ( context->world->simdWidth == 8 )
	{
		b3SolveContacts_ConvexW8( block, context );
		return;
	}
#endif

	b3SolveContacts_ConvexW4( block, context );
}

void b3ApplyRestitution_Convex( b3SolverBlock block, b3StepContext* context )
{
#if defined( B3_SIMD_HAS_WIDTH_8 )
	if ( context->world->simdWidth == 8 )
	{
		b3ApplyRestitution_ConvexW8( block, context );
		return;
	}
#endif

	b3ApplyRestitution_ConvexW4( block, context );
}

void b3StoreImpulses_Convex( b3SolverBlock block, b3StepContext* context, int workerIndex )
{
#if defined( B3_SIMD_HAS_WIDTH_8 )
	if ( context->world->simdWidth == 8 )
	{
		b3StoreImpulses_ConvexW8( block, context, workerIndex );
		return;
	}
#endif

	b3StoreImpulses_ConvexW4( block, context, workerIndex );
}

int b3GetWideContactConstraintByteCount( int simdWidth )
{
#if defined( B3_SIMD_HAS_WIDTH_8 )
	if ( simdWidth == 8 )
	{
		return b3GetWideContactConstraintByteCountW8();
	}
#else
	B3_UNUSED( simdWidth );
#endif

	return b3GetWideContactConstraintByteCountW4();
}

void b3PrepareContacts_MeshWide( b3SolverBlock block, b3StepContext* context )
{
#if defined( B3_SIMD_HAS_WIDTH_8 )
	if ( context->world->simdWidth == 8 )
	{
		b3PrepareContacts_MeshWideW8( block, context );
		return;
	}
#endif

	b3PrepareContacts_MeshWideW4( block, context );
}

void b3WarmStartContacts_MeshWide( b3SolverBlock block, b3StepContext* context )
{
#if defined( B3_SIMD_HAS_WIDTH_8 )
	if ( context->world->simdWidth == 8 )
	{
		b3WarmStartContacts_MeshWideW8( block, context );
		return;
	}
#endif

	b3WarmStartContacts_MeshWideW4( block, context );
}

void b3PushContacts_MeshWide( b3SolverBlock block, b3StepContext* context )
{
#if defined( B3_SIMD_HAS_WIDTH_8 )
	if ( context->world->simdWidth == 8 )
	{
		b3PushContacts_MeshWideW8( block, context );
		return;
	}
#endif

	b3PushContacts_MeshWideW4( block, context );
}

void b3SolveContacts_MeshWide( b3SolverBlock block, b3StepContext* context )
{
#if defined( B3_SIMD_HAS_WIDTH_8 )
	if ( context->world->simdWidth == 8 )
	{
		b3SolveContacts_MeshWideW8( block, context );
		return;
	}
#endif

	b3SolveContacts_MeshWideW4( block, context );
}

void b3ApplyRestitution_MeshWide( b3SolverBlock block, b3StepContext* context )
{
#if defined( B3_SIMD_HAS_WIDTH_8 )
	if ( context->world->simdWidth == 8 )
	{
		b3ApplyRestitution_MeshWideW8( block, context );
		return;
	}
#endif

	b3ApplyRestitution_MeshWideW4( block, context );
}

void b3StoreImpulses_MeshWide( b3SolverBlock block, b3StepContext* context, int workerIndex )
{
#if defined( B3_SIMD_HAS_WIDTH_8 )
	if ( context->world->simdWidth == 8 )
	{
		b3StoreImpulses_MeshWideW8( block, context, workerIndex );
		return;
	}
#endif

	b3StoreImpulses_MeshWideW4( block, context, workerIndex );
}

int b3GetWideMeshConstraintByteCount( int simdWidth )
{
#if defined( B3_SIMD_HAS_WIDTH_8 )
	if ( simdWidth == 8 )
	{
		return b3GetWideMeshConstraintByteCountW8();
	}
#else
	B3_UNUSED( simdWidth );
#endif

	return b3GetWideMeshConstraintByteCountW4();
}

int b3GetWideMeshManifoldByteCount( int simdWidth )
{
#if defined( B3_SIMD_HAS_WIDTH_8 )
	if ( simdWidth == 8 )
	{
		return b3GetWideMeshManifoldByteCountW8();
	}
#else
	B3_UNUSED( simdWidth );
#endif

	return b3GetWideMeshManifoldByteCountW4();
}


// KERN: soft contact (b3Shape_SetSoftContact). MuJoCo's contact law, as MuJoCo has it
// (engine_core_constraint.c: mj_diagApprox, mj_makeImpedance, mj_referenceConstraint), for the contact
// points of a shape that asks for it. Once per step, from the state the step starts with:
//   a point in touch (separation s < 0, depth r = -s) has a friction pyramid of four edges
//   e = n +- mu t1, n +- mu t2; each edge is a force f >= 0 with  R f = aref - a,
//   aref = -b v + k d(r) r   (v: the point's speed along the edge, a: its acceleration along it),
//   R = 2 mu^2 (1 + mu^2) (1 - d) / (d m)   (m: the point mass, 1 / MuJoCo's body_invweight0),
//   d(r): the impedance (solimp).
// Without friction: one row along n with R = (1 - d) / (d m). A point not in touch at the start of
// the step carries nothing in it. In each sub-step h an edge's impulse p obeys the same law,
//   v+ + p R = v- + h aref   (v-: the edge speed the last sub-step left),
// so that over the step the impulses add up to MuJoCo's force times the step.
// How it is solved: a body against one that does not move is solved together with the tree of joints
// it hangs on (b3KernSolveTrees: the rows add to the body's inertia, exactly; which edges push is found
// by trying). Two moving bodies: row by row, here.
static float b3KernPower( float x, float p )
{
	if ( p == 1.0f )
	{
		return x;
	}
	if ( p == 2.0f )
	{
		return x * x;
	}
	return powf( x, p );
}

// MuJoCo's getimpedance
static float b3KernImpedance( const float* solimp, float depth )
{
	if ( solimp[0] == solimp[1] || solimp[2] <= 0.0f )
	{
		return 0.5f * ( solimp[0] + solimp[1] );
	}
	float x = depth / solimp[2];
	if ( x >= 1.0f )
	{
		return solimp[1];
	}
	if ( x <= 0.0f )
	{
		return solimp[0];
	}
	float y;
	if ( solimp[4] == 1.0f )
	{
		y = x;
	}
	else if ( x <= solimp[3] )
	{
		y = b3KernPower( x, solimp[4] ) / b3KernPower( solimp[3], solimp[4] - 1.0f );
	}
	else
	{
		y = 1.0f - b3KernPower( 1.0f - x, solimp[4] ) / b3KernPower( 1.0f - solimp[3], solimp[4] - 1.0f );
	}
	return solimp[0] + y * ( solimp[1] - solimp[0] );
}

void b3KernPrepareSoftContacts( b3StepContext* context )
{
	context->kernSoft = NULL;
	b3World* world = context->world;
	b3GraphColor* overflow = world->constraintGraph.colors + B3_OVERFLOW_INDEX;
	b3ContactSpec* specs = overflow->contacts.data;
	int contactCount = overflow->contacts.count;

	int softCount = 0, pointCount = 0;
	for ( int index = 0; index < contactCount; ++index )
	{
		b3Contact* contact = b3Array_Get( world->contacts, specs[index].contactId );
		if ( contact->softMass > 0.0f )
		{
			softCount += 1;
			for ( int m = 0; m < contact->manifoldCount; ++m )
			{
				pointCount += contact->manifolds[m].pointCount;
			}
		}
	}
	if ( softCount == 0 || pointCount == 0 )
	{
		return;
	}

	b3KernSoft* soft = b3Alloc( sizeof( b3KernSoft ) );
	soft->contacts = b3Alloc( softCount * sizeof( b3KernSoftContact ) );
	soft->points = b3Alloc( pointCount * sizeof( b3KernSoftPoint ) );
	soft->contactCount = softCount;
	soft->pointCount = pointCount;
	context->kernSoft = soft;

	b3BodySim* bodySims = context->sims;
	b3BodyState* states = context->states;
	float warmStartScale = world->enableWarmStarting ? 1.0f : 0.0f;

	int c = 0, p = 0;
	for ( int index = 0; index < contactCount; ++index )
	{
		b3Contact* contact = b3Array_Get( world->contacts, specs[index].contactId );
		if ( contact->softMass <= 0.0f )
		{
			continue;
		}
		b3KernSoftContact* sc = soft->contacts + c++;
		sc->indexA = b3DecodeAwakeIndex( contact->encodedBodySimA );
		sc->indexB = b3DecodeAwakeIndex( contact->encodedBodySimB );
		sc->mA = sc->indexA == B3_NULL_INDEX ? 0.0f : bodySims[sc->indexA].invMass;
		sc->mB = sc->indexB == B3_NULL_INDEX ? 0.0f : bodySims[sc->indexB].invMass;
		sc->iA = sc->indexA == B3_NULL_INDEX ? b3Mat3_zero : bodySims[sc->indexA].invInertiaWorld;
		sc->iB = sc->indexB == B3_NULL_INDEX ? b3Mat3_zero : bodySims[sc->indexB].invInertiaWorld;
		sc->first = p;
		// one moving body against one that does not move: solved with the trees
		sc->state = B3_NULL_INDEX;
		sc->side = 1.0f;
		if ( sc->mA <= 0.0f && sc->mB > 0.0f )
		{
			sc->state = sc->indexB;
		}
		else if ( sc->mB <= 0.0f && sc->mA > 0.0f )
		{
			sc->state = sc->indexA;
			sc->side = -1.0f;
		}
		b3Vec3 vA = b3Vec3_zero, wA = b3Vec3_zero, vB = b3Vec3_zero, wB = b3Vec3_zero;
		if ( sc->indexA != B3_NULL_INDEX )
		{
			vA = states[sc->indexA].linearVelocity;
			wA = states[sc->indexA].angularVelocity;
		}
		if ( sc->indexB != B3_NULL_INDEX )
		{
			vB = states[sc->indexB].linearVelocity;
			wB = states[sc->indexB].angularVelocity;
		}
		float mu = contact->friction;
		for ( int m = 0; m < contact->manifoldCount; ++m )
		{
			b3Manifold* manifold = contact->manifolds + m;
			b3Vec3 n = manifold->normal;
			// the contact frame as MuJoCo makes it (mju_makeFrame): the second axis from world y, or world z
			b3Vec3 t1 = ( n.y < 0.5f && n.y > -0.5f ) ? b3Vec3_axisY : b3Vec3_axisZ;
			t1 = b3Normalize( b3Sub( t1, b3MulSV( b3Dot( n, t1 ), n ) ) );
			b3Vec3 t2 = b3Cross( n, t1 );
			for ( int i = 0; i < manifold->pointCount; ++i )
			{
				b3ManifoldPoint* mp = manifold->points + i;
				b3KernSoftPoint* sp = soft->points + p++;
				memset( sp, 0, sizeof( *sp ) );
				sp->mp = mp;
				sp->rA = mp->anchorA;
				sp->rB = mp->anchorB;
				float depth = -mp->separation;
				if ( depth <= 0.0f )
				{
					continue;
				}
				float d = b3KernImpedance( contact->softImpedance, depth );
				sp->rows = mu > 0.0f ? 4 : 1;
				sp->softness = ( mu > 0.0f ? 2.0f * mu * mu * ( 1.0f + mu * mu ) : 1.0f ) * ( 1.0f - d ) / ( d * contact->softMass );
				sp->edge[0] = mu > 0.0f ? b3Add( n, b3MulSV( mu, t1 ) ) : n;
				sp->edge[1] = b3Sub( n, b3MulSV( mu, t1 ) );
				sp->edge[2] = b3Add( n, b3MulSV( mu, t2 ) );
				sp->edge[3] = b3Sub( n, b3MulSV( mu, t2 ) );
				b3Vec3 relative = b3Sub( b3Add( vB, b3Cross( wB, sp->rB ) ), b3Add( vA, b3Cross( wA, sp->rA ) ) );
				for ( int row = 0; row < sp->rows; ++row )
				{
					b3Vec3 e = sp->edge[row];
					b3Vec3 uA = b3Cross( sp->rA, e ), uB = b3Cross( sp->rB, e );
					sp->k[row] = ( sc->mA + sc->mB ) * b3Dot( e, e ) + b3Dot( uA, b3MulMV( sc->iA, uA ) ) + b3Dot( uB, b3MulMV( sc->iB, uB ) );
					float v = b3Dot( e, relative );
					sp->speed[row] = v;
					sp->aref[row] = -contact->softDamping * v + contact->softStiffness * d * depth;
					sp->impulse[row] = sc->state == B3_NULL_INDEX ? warmStartScale * mp->normalImpulse / (float)sp->rows : 0.0f;
					// the row for the one moving body: its speed along the edge, J ( v, w )
					b3Vec3 r = sc->side > 0.0f ? sp->rB : sp->rA;
					b3Vec3 u = b3Cross( r, e );
					sp->j[row][0] = sc->side * e.x;
					sp->j[row][1] = sc->side * e.y;
					sp->j[row][2] = sc->side * e.z;
					sp->j[row][3] = sc->side * u.x;
					sp->j[row][4] = sc->side * u.y;
					sp->j[row][5] = sc->side * u.z;
				}
			}
		}
		sc->count = p - sc->first;
	}
}

// Before the trees are solved in a pass: where every row stands.
void b3KernSolveSoftContacts( b3StepContext* context, bool useBias )
{
	b3KernSoft* soft = (b3KernSoft*)context->kernSoft;
	if ( soft == NULL )
	{
		return;
	}
	b3BodyState* states = context->states;
	b3BodyState dummy = b3_identityBodyState;
	float h = context->h;
	for ( int c = 0; c < soft->contactCount; ++c )
	{
		b3KernSoftContact* sc = soft->contacts + c;
		b3BodyState* stateA = sc->indexA == B3_NULL_INDEX ? &dummy : states + sc->indexA;
		b3BodyState* stateB = sc->indexB == B3_NULL_INDEX ? &dummy : states + sc->indexB;
		b3Vec3 vA = stateA->linearVelocity, wA = stateA->angularVelocity;
		b3Vec3 vB = stateB->linearVelocity, wB = stateB->angularVelocity;
		for ( int i = 0; i < sc->count; ++i )
		{
			b3KernSoftPoint* sp = soft->points + sc->first + i;
			if ( sp->rows == 0 )
			{
				continue;
			}
			if ( sc->state != B3_NULL_INDEX )
			{
				// with the trees: g = target - speed - R * ( impulse so far in this sub-step )
				b3Vec3 relative = b3Sub( b3Add( vB, b3Cross( wB, sp->rB ) ), b3Add( vA, b3Cross( wA, sp->rA ) ) );
				for ( int row = 0; row < sp->rows; ++row )
				{
					if ( useBias )
					{
						sp->impulse[row] = 0.0f;
					}
					double target = (double)sp->speed[row] + (double)h * (double)sp->aref[row];
					sp->g[row] = target - (double)b3Dot( sp->edge[row], relative ) - (double)sp->softness * (double)sp->impulse[row];
					sp->active[row] = sp->impulse[row] > 0.0f || sp->g[row] > 0.0;
				}
				continue;
			}
			if ( useBias )
			{
				// a new sub-step: what the last one gave, to begin with
				b3Vec3 P = b3Vec3_zero;
				for ( int row = 0; row < sp->rows; ++row )
				{
					P = b3Add( P, b3MulSV( sp->impulse[row], sp->edge[row] ) );
				}
				vA = b3MulSub( vA, sc->mA, P );
				wA = b3Sub( wA, b3MulMV( sc->iA, b3Cross( sp->rA, P ) ) );
				vB = b3MulAdd( vB, sc->mB, P );
				wB = b3Add( wB, b3MulMV( sc->iB, b3Cross( sp->rB, P ) ) );
			}
			for ( int row = 0; row < sp->rows; ++row )
			{
				b3Vec3 e = sp->edge[row];
				float v = b3Dot( e, b3Sub( b3Add( vB, b3Cross( wB, sp->rB ) ), b3Add( vA, b3Cross( wA, sp->rA ) ) ) );
				float target = sp->speed[row] + h * sp->aref[row];
				float delta = -( v + sp->softness * sp->impulse[row] - target ) / ( sp->k[row] + sp->softness );
				float impulse = b3MaxFloat( sp->impulse[row] + delta, 0.0f );
				delta = impulse - sp->impulse[row];
				sp->impulse[row] = impulse;
				b3Vec3 P = b3MulSV( delta, e );
				vA = b3MulSub( vA, sc->mA, P );
				wA = b3Sub( wA, b3MulMV( sc->iA, b3Cross( sp->rA, P ) ) );
				vB = b3MulAdd( vB, sc->mB, P );
				wB = b3Add( wB, b3MulMV( sc->iB, b3Cross( sp->rB, P ) ) );
			}
		}
		if ( sc->state == B3_NULL_INDEX )
		{
			if ( sc->indexA != B3_NULL_INDEX )
			{
				stateA->linearVelocity = vA;
				stateA->angularVelocity = wA;
			}
			if ( sc->indexB != B3_NULL_INDEX )
			{
				stateB->linearVelocity = vB;
				stateB->angularVelocity = wB;
			}
		}
	}
}

// The bodies whose soft contacts are solved with the trees, for b3KernPrepareTrees.
int b3KernSoftBodyCount( b3StepContext* context )
{
	b3KernSoft* soft = (b3KernSoft*)context->kernSoft;
	return soft == NULL ? 0 : soft->contactCount;
}

int b3KernSoftBody( b3StepContext* context, int index, float* invMass, b3Matrix3* invI )
{
	b3KernSoft* soft = (b3KernSoft*)context->kernSoft;
	b3KernSoftContact* sc = soft->contacts + index;
	*invMass = sc->side > 0.0f ? sc->mB : sc->mA;
	*invI = sc->side > 0.0f ? sc->iB : sc->iA;
	return sc->state;
}

// A body's pushing rows as part of its inertia and of what drives it: ( M + sum J^T J / R ) dv = ... + sum J^T g / R.
// A row that does not push takes back what it gave earlier in this sub-step.
void b3KernSoftFold( b3StepContext* context, int state, double* work, double* rhs )
{
	b3KernSoft* soft = (b3KernSoft*)context->kernSoft;
	if ( soft == NULL )
	{
		return;
	}
	for ( int c = 0; c < soft->contactCount; ++c )
	{
		b3KernSoftContact* sc = soft->contacts + c;
		if ( sc->state != state )
		{
			continue;
		}
		for ( int i = 0; i < sc->count; ++i )
		{
			b3KernSoftPoint* sp = soft->points + sc->first + i;
			for ( int row = 0; row < sp->rows; ++row )
			{
				const double* j = sp->j[row];
				if ( sp->active[row] )
				{
					double inv = 1.0 / (double)sp->softness;
					for ( int a = 0; a < 6; ++a )
					{
						for ( int b = 0; b < 6; ++b )
						{
							work[6 * a + b] += inv * j[a] * j[b];
						}
						rhs[a] += inv * j[a] * sp->g[row];
					}
				}
				else if ( sp->impulse[row] > 0.0f )
				{
					for ( int a = 0; a < 6; ++a )
					{
						rhs[a] -= j[a] * (double)sp->impulse[row];
					}
				}
			}
		}
	}
}

// With the body's change of speed dv: does every pushing row push, and does every other row stay away?
// Rows that do not are switched; true: solve again.
bool b3KernSoftCheck( b3StepContext* context, int state, const double* dv )
{
	b3KernSoft* soft = (b3KernSoft*)context->kernSoft;
	if ( soft == NULL )
	{
		return false;
	}
	bool changed = false;
	for ( int c = 0; c < soft->contactCount; ++c )
	{
		b3KernSoftContact* sc = soft->contacts + c;
		if ( sc->state != state )
		{
			continue;
		}
		for ( int i = 0; i < sc->count; ++i )
		{
			b3KernSoftPoint* sp = soft->points + sc->first + i;
			for ( int row = 0; row < sp->rows; ++row )
			{
				const double* j = sp->j[row];
				double jdv = j[0] * dv[0] + j[1] * dv[1] + j[2] * dv[2] + j[3] * dv[3] + j[4] * dv[4] + j[5] * dv[5];
				double R = (double)sp->softness, P = (double)sp->impulse[row];
				if ( sp->active[row] )
				{
					if ( P + ( sp->g[row] - jdv ) / R < 0.0 )
					{
						sp->active[row] = false;
						changed = true;
					}
				}
				else if ( sp->g[row] + R * P - jdv > 0.0 )
				{
					sp->active[row] = true;
					changed = true;
				}
			}
		}
	}
	return changed;
}

void b3KernSoftCommit( b3StepContext* context, int state, const double* dv )
{
	b3KernSoft* soft = (b3KernSoft*)context->kernSoft;
	if ( soft == NULL )
	{
		return;
	}
	for ( int c = 0; c < soft->contactCount; ++c )
	{
		b3KernSoftContact* sc = soft->contacts + c;
		if ( sc->state != state )
		{
			continue;
		}
		for ( int i = 0; i < sc->count; ++i )
		{
			b3KernSoftPoint* sp = soft->points + sc->first + i;
			for ( int row = 0; row < sp->rows; ++row )
			{
				const double* j = sp->j[row];
				double jdv = j[0] * dv[0] + j[1] * dv[1] + j[2] * dv[2] + j[3] * dv[3] + j[4] * dv[4] + j[5] * dv[5];
				double P = sp->active[row] ? (double)sp->impulse[row] + ( sp->g[row] - jdv ) / (double)sp->softness : 0.0;
				sp->impulse[row] = P > 0.0 ? (float)P : 0.0f;
			}
		}
	}
}

// After the trees are solved in the relax pass: the sub-step ends - the speeds it leaves, and what it gave.
void b3KernRecordSoftContacts( b3StepContext* context )
{
	b3KernSoft* soft = (b3KernSoft*)context->kernSoft;
	if ( soft == NULL )
	{
		return;
	}
	b3BodyState dummy = b3_identityBodyState;
	for ( int c = 0; c < soft->contactCount; ++c )
	{
		b3KernSoftContact* sc = soft->contacts + c;
		b3BodyState* stateA = sc->indexA == B3_NULL_INDEX ? &dummy : context->states + sc->indexA;
		b3BodyState* stateB = sc->indexB == B3_NULL_INDEX ? &dummy : context->states + sc->indexB;
		for ( int i = 0; i < sc->count; ++i )
		{
			b3KernSoftPoint* sp = soft->points + sc->first + i;
			b3Vec3 relative = b3Sub( b3Add( stateB->linearVelocity, b3Cross( stateB->angularVelocity, sp->rB ) ),
									 b3Add( stateA->linearVelocity, b3Cross( stateA->angularVelocity, sp->rA ) ) );
			float sum = 0.0f;
			for ( int row = 0; row < sp->rows; ++row )
			{
				sp->speed[row] = b3Dot( sp->edge[row], relative );
				sum += sp->impulse[row];
			}
			sp->total += sum;
		}
	}
}

void b3KernFinishSoftContacts( b3StepContext* context )
{
	b3KernSoft* soft = (b3KernSoft*)context->kernSoft;
	if ( soft == NULL )
	{
		return;
	}
	for ( int i = 0; i < soft->pointCount; ++i )
	{
		b3KernSoftPoint* sp = soft->points + i;
		float sum = 0.0f;
		for ( int row = 0; row < sp->rows; ++row )
		{
			sum += sp->impulse[row];
		}
		sp->mp->normalImpulse = sum;
		sp->mp->totalNormalImpulse = sp->total;
	}
	b3Free( soft->points, soft->pointCount * sizeof( b3KernSoftPoint ) );
	b3Free( soft->contacts, soft->contactCount * sizeof( b3KernSoftContact ) );
	b3Free( soft, sizeof( b3KernSoft ) );
	context->kernSoft = NULL;
}
