// SPDX-FileCopyrightText: 2025 Erin Catto
// SPDX-License-Identifier: MIT

#include "body.h"
#include "contact_solver.h"  // KERN: soft contact
#include "joint.h"
#include "math_internal.h"
#include "physics_world.h"
#include "recording.h"
#include "solver.h"
#include "solver_set.h"

// needed for dll export
#include "box3d/box3d.h"

// Point-to-point linear constraint
// C = pB - pA
// Cdot = vB - vA
//      = vB + cross(wB, rB) - vA - cross(wA, rA)
// Cdot = J * v
// J = [-E -skew(rA) E skew(rB) ]
//
// K = J * invM * JT
//   = [(1/mA + 1/mB) * E - skew(rA) * invIA * skew(rA) - skew(rB) * invIB * skew(rB)]

// Perpendicularity constraint
// frameA = qA * localFrameA
// frameB = qB * localFrameB
// qRel = conj(frameA) * frameB
// C = [qRel.x; qRel.y]
// qRelDot = 0.5 * conj(frameA) * (wB - wA) * frameB
// Cdot = [qRelDot.x, qRelDot.y]
// Pulling out wB and wA
// sr = qRel.s
// vr = qRel.v
// Jx = 0.5 * rotate(frameA, sr * ex + cross(vr, ex))
// Jy = 0.5 * rotate(frameA, sr * ey + cross(vr, ey))

// Motor constraint
// Cdot = wB - wA
// J = [0 0 -E 0 0 E]
// K = invIA + invIB

void b3RevoluteJoint_EnableLimit( b3JointId jointId, bool enableLimit )
{
	b3World* world = b3GetWorld( jointId.world0 );
	B3_REC( world, RevoluteJointEnableLimit, jointId, enableLimit );
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	if ( enableLimit != base->revoluteJoint.enableLimit )
	{
		base->revoluteJoint.lowerImpulse = 0.0f;
		base->revoluteJoint.upperImpulse = 0.0f;
	}
	base->revoluteJoint.enableLimit = enableLimit;
}

bool b3RevoluteJoint_IsLimitEnabled( b3JointId jointId )
{
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	return base->revoluteJoint.enableLimit;
}

float b3RevoluteJoint_GetLowerLimit( b3JointId jointId )
{
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	return base->revoluteJoint.lowerAngle;
}

float b3RevoluteJoint_GetUpperLimit( b3JointId jointId )
{
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	return base->revoluteJoint.upperAngle;
}

void b3RevoluteJoint_SetLimits( b3JointId jointId, float lowerLimitRadians, float upperLimitRadians )
{
	B3_CHECK_INPUT( b3IsValidFloat( lowerLimitRadians ) );
	B3_CHECK_INPUT( b3IsValidFloat( upperLimitRadians ) );

	b3World* world = b3GetWorld( jointId.world0 );
	B3_REC( world, RevoluteJointSetLimits, jointId, lowerLimitRadians, upperLimitRadians );

	float lowerAngle = b3MinFloat( lowerLimitRadians, upperLimitRadians );
	float upperAngle = b3MaxFloat( lowerLimitRadians, upperLimitRadians );

	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	base->revoluteJoint.lowerAngle = b3ClampFloat( lowerAngle, -0.99f * B3_PI, 0.99f * B3_PI );
	base->revoluteJoint.upperAngle = b3ClampFloat( upperAngle, -0.99f * B3_PI, 0.99f * B3_PI );
}

float b3RevoluteJoint_GetAngle( b3JointId jointId )
{
	b3World* world = b3GetWorld( jointId.world0 );
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	b3WorldTransform transformA = b3GetBodyTransform( world, base->bodyIdA );
	b3WorldTransform transformB = b3GetBodyTransform( world, base->bodyIdB );

	b3Quat quatA = b3MulQuat( transformA.q, base->localFrameA.q );
	b3Quat quatB = b3MulQuat( transformB.q, base->localFrameB.q );

	if ( b3DotQuat( quatA, quatB ) < 0.0f )
	{
		// this keeps the twist angle in the range [-pi, pi]
		quatB = b3NegateQuat( quatB );
	}

	b3Quat relQ = b3InvMulQuat( quatA, quatB );

	return b3GetTwistAngle( relQ );
}

void b3RevoluteJoint_EnableSpring( b3JointId jointId, bool enableSpring )
{
	b3World* world = b3GetWorld( jointId.world0 );
	B3_REC( world, RevoluteJointEnableSpring, jointId, enableSpring );
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	if ( enableSpring != base->revoluteJoint.enableSpring )
	{
		base->revoluteJoint.springImpulse = 0.0f;
	}
	base->revoluteJoint.enableSpring = enableSpring;
}

bool b3RevoluteJoint_IsSpringEnabled( b3JointId jointId )
{
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	return base->revoluteJoint.enableSpring;
}

void b3RevoluteJoint_SetTargetAngle( b3JointId jointId, float targetRadians )
{
	B3_CHECK_INPUT( b3IsValidFloat( targetRadians ) && -B3_PI <= targetRadians && targetRadians <= B3_PI );

	b3World* world = b3GetWorld( jointId.world0 );
	B3_REC( world, RevoluteJointSetTargetAngle, jointId, targetRadians );
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	base->revoluteJoint.targetAngle = targetRadians;
}

float b3RevoluteJoint_GetTargetAngle( b3JointId jointId )
{
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	return base->revoluteJoint.targetAngle;
}

void b3RevoluteJoint_SetSpringHertz( b3JointId jointId, float hertz )
{
	B3_CHECK_INPUT( b3IsValidFloat( hertz ) && hertz >= 0.0f );

	b3World* world = b3GetWorld( jointId.world0 );
	B3_REC( world, RevoluteJointSetSpringHertz, jointId, hertz );
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	base->revoluteJoint.hertz = hertz;
}

float b3RevoluteJoint_GetSpringHertz( b3JointId jointId )
{
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	return base->revoluteJoint.hertz;
}

void b3RevoluteJoint_SetSpringDampingRatio( b3JointId jointId, float dampingRatio )
{
	B3_CHECK_INPUT( b3IsValidFloat( dampingRatio ) && dampingRatio >= 0.0f );

	b3World* world = b3GetWorld( jointId.world0 );
	B3_REC( world, RevoluteJointSetSpringDampingRatio, jointId, dampingRatio );
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	base->revoluteJoint.dampingRatio = dampingRatio;
}

float b3RevoluteJoint_GetSpringDampingRatio( b3JointId jointId )
{
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	return base->revoluteJoint.dampingRatio;
}

void b3RevoluteJoint_SetMaxSpringTorque( b3JointId jointId, float torque )
{
	B3_CHECK_INPUT( b3IsValidFloat( torque ) && torque >= 0.0f );

	b3World* world = b3GetWorld( jointId.world0 );
	B3_REC( world, RevoluteJointSetMaxSpringTorque, jointId, torque );
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	base->revoluteJoint.maxSpringTorque = torque;
}

float b3RevoluteJoint_GetMaxSpringTorque( b3JointId jointId )
{
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	return base->revoluteJoint.maxSpringTorque;
}

void b3RevoluteJoint_EnableMotor( b3JointId jointId, bool enableMotor )
{
	b3World* world = b3GetWorld( jointId.world0 );
	B3_REC( world, RevoluteJointEnableMotor, jointId, enableMotor );
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	if ( enableMotor != base->revoluteJoint.enableMotor )
	{
		base->revoluteJoint.motorImpulse = 0.0f;
	}
	base->revoluteJoint.enableMotor = enableMotor;
}

bool b3RevoluteJoint_IsMotorEnabled( b3JointId jointId )
{
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	return base->revoluteJoint.enableMotor;
}

void b3RevoluteJoint_SetMotorSpeed( b3JointId jointId, float motorSpeed )
{
	B3_CHECK_INPUT( b3IsValidFloat( motorSpeed ) );

	b3World* world = b3GetWorld( jointId.world0 );
	B3_REC( world, RevoluteJointSetMotorSpeed, jointId, motorSpeed );
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	base->revoluteJoint.motorSpeed = motorSpeed;
}

float b3RevoluteJoint_GetMotorSpeed( b3JointId jointId )
{
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	return base->revoluteJoint.motorSpeed;
}

void b3RevoluteJoint_SetMaxMotorTorque( b3JointId jointId, float maxForce )
{
	B3_CHECK_INPUT( b3IsValidFloat( maxForce ) && maxForce >= 0.0f );

	b3World* world = b3GetWorld( jointId.world0 );
	B3_REC( world, RevoluteJointSetMaxMotorTorque, jointId, maxForce );
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	base->revoluteJoint.maxMotorTorque = maxForce;
}

float b3RevoluteJoint_GetMaxMotorTorque( b3JointId jointId )
{
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	return base->revoluteJoint.maxMotorTorque;
}

// KERN: armature (see b3RevoluteJointDef::armature)
void b3RevoluteJoint_SetArmature( b3JointId jointId, float armature )
{
	B3_CHECK_INPUT( b3IsValidFloat( armature ) && armature >= 0.0f );
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	if ( base->revoluteJoint.armature == 0.0f )
	{
		base->revoluteJoint.armatureStarted = false;
	}
	base->revoluteJoint.armature = armature;
}

float b3RevoluteJoint_GetArmature( b3JointId jointId )
{
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	return base->revoluteJoint.armature;
}

float b3RevoluteJoint_GetStepMotorTorque( b3JointId jointId )
{
	// KERN: armature
	b3World* world = b3GetWorld( jointId.world0 );
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	int count = base->revoluteJoint.motorImpulseCount;
	return count > 0 ? world->inv_h * base->revoluteJoint.motorImpulseStep / (float)count : world->inv_h * base->revoluteJoint.motorImpulse;
}

float b3RevoluteJoint_GetMotorTorque( b3JointId jointId )
{
	b3World* world = b3GetWorld( jointId.world0 );
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	return world->inv_h * base->revoluteJoint.motorImpulse;
}

b3Vec3 b3GetRevoluteJointForce( b3World* world, b3JointSim* base )
{
	b3Vec3 force = b3MulSV( world->inv_h, base->revoluteJoint.linearImpulse );
	return force;
}

b3Vec3 b3GetRevoluteJointTorque( b3World* world, b3JointSim* base )
{
	b3RevoluteJoint* joint = &base->revoluteJoint;

	float axialImpulse = joint->springImpulse + joint->motorImpulse + joint->lowerImpulse - joint->upperImpulse;
	b3Vec3 angularImpulse =
		b3Add( b3MulSV( joint->perpImpulse.x, joint->perpAxisX ), b3MulSV( joint->perpImpulse.y, joint->perpAxisY ) );
	angularImpulse = b3MulAdd( angularImpulse, axialImpulse, joint->rotationAxisZ );

	return b3MulSV( world->inv_h, angularImpulse );
}

void b3PrepareRevoluteJoint( b3JointSim* base, b3StepContext* context )
{
	B3_ASSERT( base->type == b3_revoluteJoint );

	b3World* world = context->world;

	b3Body* bodyA = b3Array_Get( world->bodies, base->bodyIdA );
	b3Body* bodyB = b3Array_Get( world->bodies, base->bodyIdB );

	B3_ASSERT( bodyA->setIndex == b3_awakeSet || bodyB->setIndex == b3_awakeSet );
	b3SolverSet* setA = b3GetFixedSolverSet( world, bodyA->setIndex );
	b3SolverSet* setB = b3GetFixedSolverSet( world, bodyB->setIndex );

	int localIndexA = bodyA->localIndex;
	int localIndexB = bodyB->localIndex;

	b3BodySim* bodySimA = b3Array_Get( setA->bodySims, localIndexA );
	b3BodySim* bodySimB = b3Array_Get( setB->bodySims, localIndexB );

	base->invMassA = bodySimA->invMass;
	base->invMassB = bodySimB->invMass;
	base->invIA = bodySimA->invInertiaWorld;
	base->invIB = bodySimB->invInertiaWorld;

	b3Matrix3 invInertiaSum = b3AddMM( base->invIA, base->invIB );
	base->fixedRotation = b3Det( invInertiaSum ) < 1000.0f * FLT_MIN;

	b3RevoluteJoint* joint = &base->revoluteJoint;
	joint->indexA = bodyA->setIndex == b3_awakeSet ? localIndexA : B3_NULL_INDEX;
	joint->indexB = bodyB->setIndex == b3_awakeSet ? localIndexB : B3_NULL_INDEX;

	// Compute joint anchor frames with world space rotation, relative to center of mass
	// Avoid round-off here as much as possible.
	// b3Vec3 pf = (xf.p - c) + rot(xf.q, f.p)
	// pf = xf.p - (xf.p + rot(xf.q, lc)) + rot(xf.q, f.p)
	// pf = rot(xf.q, f.p - lc)
	joint->frameA.q = b3MulQuat( bodySimA->transform.q, base->localFrameA.q );
	joint->frameA.p = b3RotateVector( bodySimA->transform.q, b3Sub( base->localFrameA.p, bodySimA->localCenter ) );
	joint->frameB.q = b3MulQuat( bodySimB->transform.q, base->localFrameB.q );
	joint->frameB.p = b3RotateVector( bodySimB->transform.q, b3Sub( base->localFrameB.p, bodySimB->localCenter ) );

	joint->deltaCenter = b3SubPos( bodySimB->center, bodySimA->center );

	{
		// Rotation axis is the z-axis of body A.
		b3Vec3 rotationAxisZ = b3RotateVector( joint->frameA.q, b3Vec3_axisZ );
		float k = b3Dot( rotationAxisZ, b3MulMV( invInertiaSum, rotationAxisZ ) );
		joint->axialMass = k > 0.0f ? 1.0f / k : 0.0f;
		joint->rotationAxisZ = rotationAxisZ;

		// KERN: armature - a rotor that has not turned yet begins with the joint's speed
		if ( joint->armatureStarted == false )
		{
			b3BodyState dummy = b3_identityBodyState;
			b3BodyState* stateA = joint->indexA == B3_NULL_INDEX ? &dummy : context->states + joint->indexA;
			b3BodyState* stateB = joint->indexB == B3_NULL_INDEX ? &dummy : context->states + joint->indexB;
			joint->armatureSpeed = b3Dot( b3Sub( stateB->angularVelocity, stateA->angularVelocity ), rotationAxisZ );
			joint->rotorSpeed = joint->armatureSpeed; // KERN: tree - no play taken up yet
			joint->armatureStarted = true;
		}
	}

	b3Quat quatB = joint->frameB.q;
	if ( b3DotQuat( joint->frameA.q, quatB ) < 0.0f )
	{
		quatB = b3NegateQuat( quatB );
	}

	b3Quat relQ = b3InvMulQuat( joint->frameA.q, quatB );

	{
		// These are needed for warm starting
		joint->perpAxisX = b3MulSV( 0.5f, b3RotateVector( joint->frameA.q, b3Add( b3MulSV( relQ.s, b3Vec3_axisX ),
																				  b3Cross( relQ.v, b3Vec3_axisX ) ) ) );
		joint->perpAxisY = b3MulSV( 0.5f, b3RotateVector( joint->frameA.q, b3Add( b3MulSV( relQ.s, b3Vec3_axisY ),
																				  b3Cross( relQ.v, b3Vec3_axisY ) ) ) );
	}

	joint->springSoftness = b3MakeSoft( joint->hertz, joint->dampingRatio, context->h );
	joint->motorImpulseStep = 0.0f;  // KERN: armature
	joint->motorImpulseCount = 0;

	if ( context->enableWarmStarting == false )
	{
		joint->linearImpulse = b3Vec3_zero;
		joint->perpImpulse = (b3Vec2){ 0.0f, 0.0f };
		joint->motorImpulse = 0.0f;
		joint->springImpulse = 0.0f;
		joint->lowerImpulse = 0.0f;
		joint->upperImpulse = 0.0f;
	}
	else if ( base->fixedRotation )
	{
		joint->perpImpulse = (b3Vec2){ 0.0f, 0.0f };
		joint->motorImpulse = 0.0f;
		joint->springImpulse = 0.0f;
		joint->lowerImpulse = 0.0f;
		joint->upperImpulse = 0.0f;
	}
}

static void b3SolveArmature( b3RevoluteJoint* joint, b3Matrix3 iA, b3Matrix3 iB, b3Vec3* wA, b3Vec3* wB );  // KERN

void b3WarmStartRevoluteJoint( b3JointSim* base, b3StepContext* context )
{
	B3_ASSERT( base->type == b3_revoluteJoint );

	float mA = base->invMassA;
	float mB = base->invMassB;
	b3Matrix3 iA = base->invIA;
	b3Matrix3 iB = base->invIB;

	// dummy state for static bodies
	b3BodyState dummyState = b3_identityBodyState;

	b3RevoluteJoint* joint = &base->revoluteJoint;

	b3BodyState* stateA = joint->indexA == B3_NULL_INDEX ? &dummyState : context->states + joint->indexA;
	b3BodyState* stateB = joint->indexB == B3_NULL_INDEX ? &dummyState : context->states + joint->indexB;

	b3Vec3 vA = stateA->linearVelocity;
	b3Vec3 wA = stateA->angularVelocity;
	b3Vec3 vB = stateB->linearVelocity;
	b3Vec3 wB = stateB->angularVelocity;

	b3Vec3 rA = b3RotateVector( stateA->deltaRotation, joint->frameA.p );
	b3Vec3 rB = b3RotateVector( stateB->deltaRotation, joint->frameB.p );

	float axialImpulse = joint->springImpulse + joint->motorImpulse + joint->lowerImpulse - joint->upperImpulse;
	b3Vec3 angularImpulse =
		b3Add( b3MulSV( joint->perpImpulse.x, joint->perpAxisX ), b3MulSV( joint->perpImpulse.y, joint->perpAxisY ) );
	angularImpulse = b3MulAdd( angularImpulse, axialImpulse, joint->rotationAxisZ );

	vA = b3MulSub( vA, mA, joint->linearImpulse );
	wA = b3Sub( wA, b3MulMV( iA, b3Add( b3Cross( rA, joint->linearImpulse ), angularImpulse ) ) );

	vB = b3MulAdd( vB, mB, joint->linearImpulse );
	wB = b3Add( wB, b3MulMV( iB, b3Add( b3Cross( rB, joint->linearImpulse ), angularImpulse ) ) );

	// KERN: armature - the warm start's impulses were found for link and rotor together: the rotor
	// takes its share at once, before any other constraint sees the link's speed
	if ( base->fixedRotation == false && joint->armature > 0.0f )
	{
		b3SolveArmature( joint, iA, iB, &wA, &wB );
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

// KERN: armature. A rotor of inertia I behind a gear turns with the joint: its speed (as the joint sees
// it) is a state of the joint, armatureSpeed, and one rigid row holds it to the joint speed:
//   jointSpeed - armatureSpeed = 0,   lambda = -(jointSpeed - armatureSpeed) / (k + 1 / I)
// lambda turns the two bodies about the axis (k) and the rotor the other way (1 / I). What one pass
// leaves of the difference stays in the rotor's speed for the next pass and the next sub-step, so
// the rotor's momentum is never lost - in a chain of joints the rows converge over the sub-steps
// as the other constraints do. It acts on the relative rotation only: bodies turning together do
// not turn the rotor in its housing.
static void b3SolveArmature( b3RevoluteJoint* joint, b3Matrix3 iA, b3Matrix3 iB, b3Vec3* wA, b3Vec3* wB )
{
	b3Vec3 axis = joint->rotationAxisZ;
	b3Vec3 gA = b3MulMV( iA, axis );
	b3Vec3 gB = b3MulMV( iB, axis );
	float k = b3Dot( axis, b3Add( gA, gB ) );
	if ( k > 0.0f )
	{
		float inv = 1.0f / joint->armature;
		float speed = b3Dot( b3Sub( *wB, *wA ), axis );
		float lambda = -( speed - joint->armatureSpeed ) / ( k + inv );
		joint->armatureSpeed -= lambda * inv;
		*wA = b3MulSub( *wA, lambda, gA );
		*wB = b3MulAdd( *wB, lambda, gB );
	}
}

void b3SolveRevoluteJoint( b3JointSim* base, b3StepContext* context, bool useBias )
{
	float mA = base->invMassA;
	float mB = base->invMassB;
	b3Matrix3 iA = base->invIA;
	b3Matrix3 iB = base->invIB;

	// dummy state for static bodies
	b3BodyState dummyState = b3_identityBodyState;

	b3RevoluteJoint* joint = &base->revoluteJoint;
	b3BodyState* stateA = joint->indexA == B3_NULL_INDEX ? &dummyState : context->states + joint->indexA;
	b3BodyState* stateB = joint->indexB == B3_NULL_INDEX ? &dummyState : context->states + joint->indexB;

	b3Vec3 vA = stateA->linearVelocity;
	b3Vec3 wA = stateA->angularVelocity;
	b3Vec3 vB = stateB->linearVelocity;
	b3Vec3 wB = stateB->angularVelocity;

	bool fixedRotation = base->fixedRotation;
	b3Quat quatA = b3MulQuat( stateA->deltaRotation, joint->frameA.q );
	b3Quat quatB = b3MulQuat( stateB->deltaRotation, joint->frameB.q );

	if ( b3DotQuat( quatA, quatB ) < 0.0f )
	{
		// this keeps the rotation angle in the range [-pi, pi]
		quatB = b3NegateQuat( quatB );
	}

	b3Quat relQ = b3InvMulQuat( quatA, quatB );

	// KERN: armature - the rotor answers what the forces and the other constraints did to the joint speed
	if ( fixedRotation == false && joint->armature > 0.0f )
	{
		b3SolveArmature( joint, iA, iB, &wA, &wB );
	}

	if ( fixedRotation == false && ( joint->enableSpring || joint->enableMotor || joint->enableLimit ) )
	{
		b3Vec3 axis = joint->rotationAxisZ;
		b3Vec3 gA = b3MulMV( iA, axis );
		b3Vec3 gB = b3MulMV( iB, axis );
		float k = b3Dot( axis, b3Add( gA, gB ) );

		// KERN: armature - spring, motor and limits move the rotor with the link: their row has the
		// inertia of both, and the rotor takes its share of their impulse right after (below).
		float axialMass = joint->axialMass;
		if ( joint->armature > 0.0f && k > 0.0f )
		{
			axialMass += joint->armature;
			k = 1.0f / axialMass;
		}
		float axialCdot = b3Dot( b3Sub( wB, wA ), axis );
		float axialImpulse = 0.0f;

		// Solve spring
		if ( joint->enableSpring )
		{
			// Get the substep relative rotation
			float targetAngle = joint->targetAngle;
			float angle = b3GetTwistAngle( relQ );
			float c = b3UnwindAngle( angle - targetAngle );

			float bias = joint->springSoftness.biasRate * c;
			float massScale = joint->springSoftness.massScale;
			float impulseScale = joint->springSoftness.impulseScale;

			float maxImpulse = context->h * joint->maxSpringTorque;
			float oldImpulse = joint->springImpulse;
			// KERN: armature - the axial mass with the rotor
			float deltaImpulse = -massScale * axialMass * ( axialCdot + bias ) - impulseScale * oldImpulse;
			float newImpulse = oldImpulse + deltaImpulse;
			if ( newImpulse < -maxImpulse || maxImpulse < newImpulse )
			{
				newImpulse = b3ClampFloat( newImpulse, -maxImpulse, maxImpulse );
				deltaImpulse = newImpulse - oldImpulse;
			}
			joint->springImpulse = newImpulse;

			axialCdot += k * deltaImpulse;
			axialImpulse += deltaImpulse;
		}

		if ( joint->enableMotor )
		{
			float cdot = axialCdot - joint->motorSpeed;
			float oldImpulse = joint->motorImpulse;
			float maxImpulse = joint->maxMotorTorque * context->h;
			float deltaImpulse =
				b3ClampFloat( -axialMass * cdot, -maxImpulse - oldImpulse, maxImpulse - oldImpulse );
			joint->motorImpulse = oldImpulse + deltaImpulse;

			axialCdot += k * deltaImpulse;
			axialImpulse += deltaImpulse;
		}

		if ( useBias == false )
		{
			// KERN: armature - the sub-step ends: what the motor gave in it
			joint->motorImpulseStep += joint->enableMotor ? joint->motorImpulse : 0.0f;
			joint->motorImpulseCount += 1;
		}

		// KERN: tree - a soft limit is a row of its tree's step (b3RevoluteJoint_SetSoftLimit)
		if ( joint->enableLimit && ( joint->kernTree == false || joint->limitSoftness <= 0.0f ) )
		{
			float angle = b3GetTwistAngle( relQ );

			// todo does an updated twist axis help?

			// Lower limit
			{
				float c = angle - joint->lowerAngle;
				float bias = 0.0f;
				float massScale = 1.0f;
				float impulseScale = 0.0f;
				if ( c > 0.0f )
				{
					// speculation
					bias = c * context->inv_h;
				}
				else if ( useBias )
				{
					bias = base->constraintSoftness.biasRate * c;
					massScale = base->constraintSoftness.massScale;
					impulseScale = base->constraintSoftness.impulseScale;
				}

				float oldImpulse = joint->lowerImpulse;
				float deltaImpulse = b3MaxFloat(
					// KERN: armature - the axial mass with the rotor
					-massScale * axialMass * ( axialCdot + bias ) - impulseScale * oldImpulse, -oldImpulse );
				joint->lowerImpulse = oldImpulse + deltaImpulse;

				axialCdot += k * deltaImpulse;
				axialImpulse += deltaImpulse;
			}

			// Upper limit
			{
				float c = joint->upperAngle - angle;
				float bias = 0.0f;
				float massScale = 1.0f;
				float impulseScale = 0.0f;
				if ( c > 0.0f )
				{
					// speculation
					bias = c * context->inv_h;
				}
				else if ( useBias )
				{
					bias = base->constraintSoftness.biasRate * c;
					massScale = base->constraintSoftness.massScale;
					impulseScale = base->constraintSoftness.impulseScale;
				}

				// sign flipped on Cdot
				float cdot = -axialCdot;
				float oldImpulse = joint->upperImpulse;
				float deltaImpulse = b3MaxFloat(
					// KERN: armature - the axial mass with the rotor
					-massScale * axialMass * ( cdot + bias ) - impulseScale * oldImpulse, -oldImpulse );
				joint->upperImpulse = oldImpulse + deltaImpulse;

				// sign flipped on applied impulse
				axialImpulse -= deltaImpulse;
			}
		}

		wA = b3MulSub( wA, axialImpulse, gA );
		wB = b3MulAdd( wB, axialImpulse, gB );

		if ( joint->armature > 0.0f )
		{
			b3SolveArmature( joint, iA, iB, &wA, &wB );  // KERN
		}
	}

	// KERN: tree - a joint of a tree has its point, alignment and rotor rows solved with the tree
	// (b3KernSolveTrees); here only its spring, motor and limits, with the rotor's share above.
	bool inTree = joint->kernTree;

	// Collinearity constraint
	if ( fixedRotation == false && inTree == false )
	{
		b3Vec2 bias = { 0.0f, 0.0f };
		float massScale = 1.0f;
		float impulseScale = 0.0f;

		if ( useBias )
		{
			b3Vec2 c = { relQ.v.x, relQ.v.y };
			bias = b3MulSV2( base->constraintSoftness.biasRate, c );
			massScale = base->constraintSoftness.massScale;
			impulseScale = base->constraintSoftness.impulseScale;
		}

		// Collinearity constraint as 2-by-2
		b3Vec3 perpAxisX = b3MulSV(
			0.5f, b3RotateVector( quatA, b3Add( b3MulSV( relQ.s, b3Vec3_axisX ), b3Cross( relQ.v, b3Vec3_axisX ) ) ) );
		b3Vec3 perpAxisY = b3MulSV(
			0.5f, b3RotateVector( quatA, b3Add( b3MulSV( relQ.s, b3Vec3_axisY ), b3Cross( relQ.v, b3Vec3_axisY ) ) ) );
		joint->perpAxisX = perpAxisX;
		joint->perpAxisY = perpAxisY;

		b3Matrix3 invInertiaSum = b3AddMM( iA, iB );
		float kxx = b3Dot( perpAxisX, b3MulMV( invInertiaSum, perpAxisX ) );
		float kyy = b3Dot( perpAxisY, b3MulMV( invInertiaSum, perpAxisY ) );
		float kxy = b3Dot( perpAxisX, b3MulMV( invInertiaSum, perpAxisY ) );

		b3Matrix2 k = { { kxx, kxy }, { kxy, kyy } };

		b3Vec3 wRel = b3Sub( wB, wA );
		b3Vec2 cdot = { b3Dot( wRel, perpAxisX ), b3Dot( wRel, perpAxisY ) };
		b3Vec2 oldImpulse = joint->perpImpulse;
		b3Vec2 solution = b3Solve2( k, b3Add2( cdot, bias ) );
		b3Vec2 deltaImpulse = b3Sub2( b3MulSV2( -massScale, solution ), b3MulSV2( impulseScale, oldImpulse ) );
		joint->perpImpulse = b3Add2( joint->perpImpulse, deltaImpulse );

		b3Vec3 angularImpulse = b3Add( b3MulSV( deltaImpulse.x, perpAxisX ), b3MulSV( deltaImpulse.y, perpAxisY ) );
		wA = b3Sub( wA, b3MulMV( iA, angularImpulse ) );
		wB = b3Add( wB, b3MulMV( iB, angularImpulse ) );
	}

	// Solve point-to-point constraint
	if ( inTree == false )  // KERN: tree
	{
		b3Vec3 rA = b3RotateVector( stateA->deltaRotation, joint->frameA.p );
		b3Vec3 rB = b3RotateVector( stateB->deltaRotation, joint->frameB.p );

		b3Vec3 cdot = b3Sub( b3Sub( b3Add( vB, b3Cross( wB, rB ) ), vA ), b3Cross( wA, rA ) );

		b3Vec3 bias = b3Vec3_zero;
		float massScale = 1.0f;
		float impulseScale = 0.0f;
		if ( useBias )
		{
			b3Vec3 dcA = stateA->deltaPosition;
			b3Vec3 dcB = stateB->deltaPosition;

			b3Vec3 separation = b3Add( b3Add( b3Sub( dcB, dcA ), b3Sub( rB, rA ) ), joint->deltaCenter );

			bias = b3MulSV( base->constraintSoftness.biasRate, separation );
			massScale = base->constraintSoftness.massScale;
			impulseScale = base->constraintSoftness.impulseScale;
		}

		b3Vec3 b = b3SolvePointConstraint( mA, mB, base->invIA, base->invIB, rA, rB, b3Add( cdot, bias ) );

		b3Vec3 impulse = b3Sub( b3MulSV( -massScale, b ), b3MulSV( impulseScale, joint->linearImpulse ) );
		joint->linearImpulse = b3Add( joint->linearImpulse, impulse );

		vA = b3MulSub( vA, mA, impulse );
		wA = b3Sub( wA, b3MulMV( iA, b3Cross( rA, impulse ) ) );
		vB = b3MulAdd( vB, mB, impulse );
		wB = b3Add( wB, b3MulMV( iB, b3Cross( rB, impulse ) ) );
	}

	// KERN: armature - and what the joint's point and axis constraints did to the joint speed
	if ( fixedRotation == false && joint->armature > 0.0f && inTree == false )
	{
		b3SolveArmature( joint, iA, iB, &wA, &wB );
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

void b3DrawRevoluteJoint( b3DebugDraw* draw, b3JointSim* base, b3WorldTransform transformA, b3WorldTransform transformB,
						  float scale )
{
	b3WorldTransform frameA = b3MulWorldTransforms( transformA, base->localFrameA );

	float length1 = 0.1f * scale;
	draw->DrawSegmentFcn( frameA.p,
						  b3OffsetPos( frameA.p, b3MulSV( length1, b3RotateVector( frameA.q, b3Vec3_axisX ) ) ),
						  b3_colorRed, draw->context );
	draw->DrawSegmentFcn( frameA.p,
						  b3OffsetPos( frameA.p, b3MulSV( length1, b3RotateVector( frameA.q, b3Vec3_axisY ) ) ),
						  b3_colorGreen, draw->context );
	draw->DrawSegmentFcn( frameA.p,
						  b3OffsetPos( frameA.p, b3MulSV( length1, b3RotateVector( frameA.q, b3Vec3_axisZ ) ) ),
						  b3_colorBlue, draw->context );

	b3WorldTransform frameB = b3MulWorldTransforms( transformB, base->localFrameB );

	b3RevoluteJoint* joint = &base->revoluteJoint;
	enum
	{
		kSliceCount = 16
	};

	// Twist limit
	if ( joint->enableLimit )
	{
		b3Quat quatA = frameA.q;
		b3Quat quatB = frameB.q;

		if ( b3DotQuat( quatA, quatB ) < 0.0f )
		{
			// this keeps the twist angle in the range [-pi, pi]
			quatB = b3NegateQuat( quatB );
		}

		b3Quat relQ = b3InvMulQuat( quatA, quatB );

		const float wedgeRadius = 0.2f * scale;
		for ( int index = 0; index < kSliceCount; ++index )
		{
			float t1 = (float)( index + 0 ) / kSliceCount;
			float alpha1 = ( 1.0f - t1 ) * joint->lowerAngle + t1 * joint->upperAngle;
			float t2 = (float)( index + 1 ) / kSliceCount;
			float alpha2 = ( 1.0f - t2 ) * joint->lowerAngle + t2 * joint->upperAngle;

			b3Vec3 vertex1 = { wedgeRadius * b3Cos( alpha1 ), wedgeRadius * b3Sin( alpha1 ), 0.0f };
			b3Vec3 vertex2 = { wedgeRadius * b3Cos( alpha2 ), wedgeRadius * b3Sin( alpha2 ), 0.0f };

			if ( index == 0 )
			{
				draw->DrawSegmentFcn( frameA.p, b3TransformWorldPoint( frameA, vertex1 ), b3_colorCyan, draw->context );
			}

			if ( index == kSliceCount - 1 )
			{
				draw->DrawSegmentFcn( b3TransformWorldPoint( frameA, vertex2 ), frameA.p, b3_colorCyan, draw->context );
			}
			draw->DrawSegmentFcn( b3TransformWorldPoint( frameA, vertex1 ), b3TransformWorldPoint( frameA, vertex2 ),
								  b3_colorCyan, draw->context );
		}

		float twistAngle = b3GetTwistAngle( relQ );
		b3Vec3 p2 = { wedgeRadius * b3Cos( twistAngle ), wedgeRadius * b3Sin( twistAngle ), 0.0f };
		draw->DrawSegmentFcn( frameA.p, b3TransformWorldPoint( frameA, p2 ), b3_colorYellow, draw->context );
	}
}

// KERN: tree. The geared revolute joints of a robot (b3RevoluteJointDef::armature > 0), solved together.
//
// Why: a rotor carries a hundred to two thousand times its link's inertia, and between two such joints
// there can be a link of a few grams (a hip bracket). Rows solved one after the other pass momentum
// through that link only as fast as the link itself carries it: the leg then hangs on its rotor like on
// a soft damper of about (link inertia) / (sub-step) instead of a gear. So the rows that hold such
// joints together - per joint the point (3), the alignment of the axis (2) and the rotor (1) - are
// solved here for all joints of a tree at once, exactly:
//   ( K + G ) x = -( C( v ) + bias + G * impulse so far ),   K = J W J^T ( + 1 / armature on a rotor row )
// with G Box3D's own softness for the point and the alignment rows (b3Softness, as in
// b3SolveRevoluteJoint) and none for the rotor. A tree has no fill-in: from the leaves to the root each
// joint is folded into its parent body's inertia (6 by 6), then the root moves and the rest follows.
// The joints' springs, motors and limits stay rows of their own (b3SolveRevoluteJoint), before this.
// A joint that would close a loop among these joints keeps all its rows there.
// In double: the system mixes inertias seven orders of magnitude apart.

typedef struct b3KernTreeBody
{
	int state;		 // index of the body's state
	int parentJoint; // index into the tree's joints, B3_NULL_INDEX: a root
	bool reached;
	double mass[36]; // the body's own mass matrix (linear, angular)
	double work[36]; // with its children folded in
	double inv[36];
	double rhs[6];
	double dv[6];
	double vstar[6]; // the step's solve: the speed the step's own forces alone would leave
} b3KernTreeBody;

typedef struct b3KernTreeJoint
{
	b3JointSim* sim;
	int child, parent; // body indices; the parent may be the world ( B3_NULL_INDEX )
	double sign;	   // +1: the child is the joint's body B
	bool used;
	double jc[36], jp[36];
	double sinv[36];
	double t[36];
	double r[6];
	double x[6];
	// the step's solve: the joint's friction as a state of its rotor (see b3KernSolveTreesIn)
	int friction;	  // 0: sticks (softly), +1 / -1: slides with the full friction, 2: none
	double rotorSpeed;	  // the speed the joint's axial row is held to: the drive train as the link sees it
	double rotorInertia;  // and what that row weighs (see b3KernDriveRow)
	double frictionImpulse;
	// the drive train behind the row: the rotor ( ms w' = cs - lambda ) and, with gear play, the play
	// ( lambda = -kb q' + cb ); the play's limit ( 0: free, +1: at its lower end, -1: at its upper end,
	// side: which end it is beyond at all ) as a soft row ( impulse = ( gl - q' ) / rl )
	double ms, cs, kb, cb;
	int limit, side;
	double gl, rl;
	double limitImpulse;
	// the joint's own limit (b3RevoluteJoint_SetSoftLimit), a soft row on the rotor's speed as the
	// friction's is ( impulse = ( gs - ws' ) / rs ): stop 0: free, +1: at its lower end, -1: at its upper
	// end; stopSide: which end the rotor is beyond at all
	int stop, stopSide;
	double gs, rs;
	double stopImpulse;
	double servoEnd, playEnd; // the rotor's and the play's speed after the step
} b3KernTreeJoint;

typedef struct b3KernTree
{
	int capacity, bodyCapacity;
	int bodyCount, jointCount;
	int* order; // the tree's joints, parents before children
	b3KernTreeBody* bodies;
	b3KernTreeJoint* joints;
} b3KernTree;

// a (n by n, symmetric positive definite, row major) -> its inverse. False: not positive definite.
static bool b3KernInvert6( double* a )
{
	// Every sum below is formed with the same operations in the same order as one entry alone (k
	// ascending): bit for bit the results of the row-by-row, column-by-column form. Only the loops are
	// turned, so that independent entries stand side by side in the innermost loop (the vector unit).
	// Cholesky, column by column: the column's entries below the diagonal together.
	double l[36];
	for ( int j = 0; j < 6; ++j )
	{
		double v[6];
		for ( int i = j; i < 6; ++i )
		{
			v[i] = a[6 * i + j];
		}
		for ( int k = 0; k < j; ++k )
		{
			double ljk = l[6 * j + k];
			for ( int i = j; i < 6; ++i )
			{
				v[i] -= l[6 * i + k] * ljk;
			}
		}
		if ( !( v[j] > 0.0 ) )
		{
			return false;
		}
		double d = sqrt( v[j] );
		l[6 * j + j] = d;
		for ( int i = j + 1; i < 6; ++i )
		{
			l[6 * i + j] = v[i] / d;
		}
	}
	// L y = I and L^T x = y for the identity's six columns together
	double y[36];
	for ( int i = 0; i < 6; ++i )
	{
		double v[6];
		for ( int c = 0; c < 6; ++c )
		{
			v[c] = i == c ? 1.0 : 0.0;
		}
		for ( int k = 0; k < i; ++k )
		{
			double lik = l[6 * i + k];
			for ( int c = 0; c < 6; ++c )
			{
				v[c] -= lik * y[6 * k + c];
			}
		}
		double d = l[6 * i + i];
		for ( int c = 0; c < 6; ++c )
		{
			y[6 * i + c] = v[c] / d;
		}
	}
	for ( int i = 5; i >= 0; --i )
	{
		double v[6];
		for ( int c = 0; c < 6; ++c )
		{
			v[c] = y[6 * i + c];
		}
		for ( int k = i + 1; k < 6; ++k )
		{
			double lki = l[6 * k + i];
			for ( int c = 0; c < 6; ++c )
			{
				v[c] -= lki * a[6 * k + c];
			}
		}
		double d = l[6 * i + i];
		for ( int c = 0; c < 6; ++c )
		{
			a[6 * i + c] = v[c] / d;
		}
	}
	return true;
}

// (a row's six sums side by side, each over k in the same order as one sum alone: bit for bit the same)
static void b3KernMul6( const double* a, const double* b, double* out ) // out = a b
{
	for ( int i = 0; i < 6; ++i )
	{
		double s[6] = { 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 };
		for ( int k = 0; k < 6; ++k )
		{
			double aik = a[6 * i + k];
			for ( int j = 0; j < 6; ++j )
			{
				s[j] += aik * b[6 * k + j];
			}
		}
		for ( int j = 0; j < 6; ++j )
		{
			out[6 * i + j] = s[j];
		}
	}
}

static void b3KernMulT6( const double* a, const double* b, double* out ) // out = a b^T
{
	double bt[36]; // b^T, so that a row's six sums run side by side (as in b3KernMul6)
	for ( int j = 0; j < 6; ++j )
	{
		for ( int k = 0; k < 6; ++k )
		{
			bt[6 * k + j] = b[6 * j + k];
		}
	}
	b3KernMul6( a, bt, out );
}

// The six rows of a joint for one of its bodies: the point, the two alignment axes, the rotor.
static void b3KernRows( double sign, b3Vec3 r, b3Vec3 perpX, b3Vec3 perpY, b3Vec3 axis, double* j )
{
	for ( int i = 0; i < 36; ++i )
	{
		j[i] = 0.0;
	}
	// v + w x r: the linear part is the identity, the angular part -[r]x
	j[0] = j[7] = j[14] = sign;
	j[4] = sign * r.z;
	j[5] = -sign * r.y;
	j[9] = -sign * r.z;
	j[11] = sign * r.x;
	j[15] = sign * r.y;
	j[16] = -sign * r.x;
	j[21] = sign * perpX.x;
	j[22] = sign * perpX.y;
	j[23] = sign * perpX.z;
	j[27] = sign * perpY.x;
	j[28] = sign * perpY.y;
	j[29] = sign * perpY.z;
	j[33] = sign * axis.x;
	j[34] = sign * axis.y;
	j[35] = sign * axis.z;
}

static int b3KernTreeBodyOf( b3KernTree* tree, int state, float invMass, b3Matrix3 invI )
{
	if ( state == B3_NULL_INDEX || invMass <= 0.0f )
	{
		return B3_NULL_INDEX;
	}
	for ( int i = 0; i < tree->bodyCount; ++i )
	{
		if ( tree->bodies[i].state == state )
		{
			return i;
		}
	}
	b3KernTreeBody* body = tree->bodies + tree->bodyCount;
	body->state = state;
	body->parentJoint = B3_NULL_INDEX;
	body->reached = false;
	// the mass matrix from the inverse ones the joints solve with
	double a = invI.cx.x, b = invI.cy.x, c = invI.cz.x, d = invI.cy.y, e = invI.cz.y, f = invI.cz.z;
	double det = a * ( d * f - e * e ) - b * ( b * f - c * e ) + c * ( b * e - c * d );
	if ( !( det > 0.0 ) )
	{
		return -2; // does not turn freely (a fixed rotation): not a body of a tree
	}
	for ( int i = 0; i < 36; ++i )
	{
		body->mass[i] = 0.0;
	}
	body->mass[0] = body->mass[7] = body->mass[14] = 1.0 / (double)invMass;
	body->mass[21] = ( d * f - e * e ) / det;
	body->mass[22] = body->mass[27] = ( c * e - b * f ) / det;
	body->mass[23] = body->mass[33] = ( b * e - c * d ) / det;
	body->mass[28] = ( a * f - c * c ) / det;
	body->mass[29] = body->mass[34] = ( b * c - a * e ) / det;
	body->mass[35] = ( a * d - b * b ) / det;
	return tree->bodyCount++;
}

static void b3KernSolveTreesIn( b3StepContext* context, bool useBias, bool step );

// KERN: tree - the drive train of a joint as the one axial row of its tree: lambda = -inertia ( w' - speed )
// for the joint's speed w' after the step. Behind it, as MuJoCo has a servo joint with a play joint in
// series: the rotor (armature a, its own speed ws, the drive's torque and damping, the friction as a
// soft row or at its limit) and, with gear play, the play between rotor and link (its own inertia and
// damping, a soft row at an end of its range):
//   rotor:  ms ws' = cs - lambda           play:  lambda = -kb q' + cb,   q' = w' - ws'
// (the joint's own limit, b3RevoluteJoint_SetSoftLimit, is a soft row of the rotor too: beyond an end
// of its range it weighs 1 / R more and heads for ws + side dt aref)
//   =>  lambda = -( kb ms / ( ms + kb ) ) ( w' - ( cs / ms + cb / kb ) )
// pass 0: a sub-step - the row only holds the joint's speed, with what it weighed in the step.
// pass 1: the step's solve. pass 2: the step's last pass, as MuJoCo's Euler integrator ends a step: the
// friction's, the limits' and the contacts' impulses stay as pass 1 found them and the damping is
// taken implicitly ( M + h D ).
static void b3KernDriveRow( b3RevoluteJoint* joint, b3KernTreeJoint* tj, double dt, int pass )
{
	bool play = joint->playUpper > joint->playLower;
	if ( pass == 0 )
	{
		tj->rotorSpeed = (double)joint->armatureSpeed;
		tj->rotorInertia = play && joint->rowInertia > 0.0f ? (double)joint->rowInertia : (double)joint->armature;
		return;
	}
	double ws = play ? (double)joint->rotorSpeed : (double)joint->armatureSpeed;
	double a = (double)joint->armature;
	double drive = dt * ( (double)joint->rotorTorque - (double)joint->rotorDamping * ws );
	double ms = a, cs = a * ws + drive;
	if ( pass == 1 )
	{
		if ( tj->friction == 0 )
		{
			double held = 1.0 / (double)joint->frictionSoftness;
			double target = ( 1.0 - (double)joint->frictionRate * dt ) * ws;
			ms += held;
			cs += held * target;
		}
		else if ( tj->friction != 2 )
		{
			cs += (double)tj->friction * (double)joint->frictionLoss * dt;
		}
		if ( tj->stop != 0 )
		{
			ms += 1.0 / tj->rs;
			cs += tj->gs / tj->rs;
		}
	}
	else
	{
		ms += dt * (double)joint->rotorDamping;
		cs = ms * ws + drive + tj->frictionImpulse + tj->stopImpulse;
	}
	tj->ms = ms;
	tj->cs = cs;
	if ( play == false )
	{
		tj->rotorInertia = ms;
		tj->rotorSpeed = cs / ms;
		return;
	}
	double q = (double)joint->armatureSpeed - ws; // the play's speed
	double push = -dt * (double)joint->playDamping * q;
	double kb = (double)joint->playArmature, cb = kb * q + push;
	if ( pass == 1 )
	{
		if ( tj->limit != 0 )
		{
			kb += 1.0 / tj->rl;
			cb += tj->gl / tj->rl;
		}
	}
	else
	{
		kb += dt * (double)joint->playDamping;
		cb = kb * q + push + tj->limitImpulse;
	}
	tj->kb = kb;
	tj->cb = cb;
	tj->rotorInertia = kb * ms / ( ms + kb );
	tj->rotorSpeed = cs / ms + cb / kb;
}

// Which joints make up the trees of this step, and who is whose parent. Called once per step, after the
// joints are prepared: until the next step the chosen joints' own point, alignment and rotor rows rest.
void b3KernPrepareTrees( b3StepContext* context )
{
	context->kernTree = NULL;
	b3ConstraintGraph* graph = context->graph;

	int candidates = 0;
	for ( int colorIndex = 0; colorIndex < B3_GRAPH_COLOR_COUNT; ++colorIndex )
	{
		b3JointSim* sims = graph->colors[colorIndex].jointSims.data;
		int count = graph->colors[colorIndex].jointSims.count;
		for ( int i = 0; i < count; ++i )
		{
			if ( sims[i].type == b3_revoluteJoint )
			{
				sims[i].revoluteJoint.kernTree = false;
				candidates += sims[i].revoluteJoint.armature > 0.0f && sims[i].fixedRotation == false;
			}
		}
	}
	// (bodies with soft contacts are solved here too, with or without joints: b3KernSoftFold)
	int softBodies = b3KernSoftBodyCount( context );
	if ( candidates == 0 && softBodies == 0 )
	{
		return;
	}

	b3KernTree* tree = b3Alloc( sizeof( b3KernTree ) );
	tree->capacity = candidates > 0 ? candidates : 1;
	tree->bodyCapacity = 2 * candidates + softBodies + 1;
	tree->bodyCount = 0;
	tree->jointCount = 0;
	tree->order = b3Alloc( tree->capacity * sizeof( int ) );
	tree->bodies = b3Alloc( tree->bodyCapacity * sizeof( b3KernTreeBody ) );
	tree->joints = b3Alloc( tree->capacity * sizeof( b3KernTreeJoint ) );

	// the joints with their two bodies, in the order of the graph's colours: the same on every machine
	b3KernTreeJoint* joints = tree->joints;
	for ( int colorIndex = 0; colorIndex < B3_GRAPH_COLOR_COUNT; ++colorIndex )
	{
		b3JointSim* sims = graph->colors[colorIndex].jointSims.data;
		int count = graph->colors[colorIndex].jointSims.count;
		for ( int i = 0; i < count; ++i )
		{
			b3JointSim* sim = sims + i;
			if ( sim->type != b3_revoluteJoint || sim->revoluteJoint.armature <= 0.0f || sim->fixedRotation )
			{
				continue;
			}
			int a = b3KernTreeBodyOf( tree, sim->revoluteJoint.indexA, sim->invMassA, sim->invIA );
			int b = b3KernTreeBodyOf( tree, sim->revoluteJoint.indexB, sim->invMassB, sim->invIB );
			if ( a == -2 || b == -2 || ( a == B3_NULL_INDEX && b == B3_NULL_INDEX ) )
			{
				continue;
			}
			b3KernTreeJoint* joint = joints + tree->jointCount++;
			joint->sim = sim;
			joint->parent = a; // (until it is rooted: body A and body B)
			joint->child = b;
			joint->used = false;
		}
	}

	// Rooting. A body reached from the world or, in a free robot, from its heaviest body takes the joint
	// it was reached through as its parent joint; a joint between two bodies already reached would close
	// a loop and is left to its own rows.
	int n = tree->jointCount;
	int ordered = 0;
	for ( ;; )
	{
		bool grew = true;
		while ( grew )
		{
			grew = false;
			for ( int i = 0; i < n; ++i )
			{
				b3KernTreeJoint* joint = joints + i;
				if ( joint->used )
				{
					continue;
				}
				int a = joint->parent, b = joint->child;
				bool reachedA = a == B3_NULL_INDEX || tree->bodies[a].reached;
				bool reachedB = b == B3_NULL_INDEX || tree->bodies[b].reached;
				if ( reachedA == false && reachedB == false )
				{
					continue;
				}
				joint->used = true;
				if ( reachedA && reachedB )
				{
					joint->sim = NULL; // closes a loop
					continue;
				}
				joint->sign = 1.0;
				if ( reachedB )
				{
					joint->parent = b;
					joint->child = a;
					joint->sign = -1.0;
				}
				tree->bodies[joint->child].reached = true;
				tree->bodies[joint->child].parentJoint = i;
				tree->order[ordered++] = i;
				grew = true;
			}
		}

		// a free tree: begin at the heaviest body not reached yet
		int root = B3_NULL_INDEX;
		for ( int i = 0; i < n; ++i )
		{
			if ( joints[i].used )
			{
				continue;
			}
			int ends[2] = { joints[i].parent, joints[i].child };
			for ( int e = 0; e < 2; ++e )
			{
				int body = ends[e];
				if ( body != B3_NULL_INDEX && tree->bodies[body].reached == false &&
					 ( root == B3_NULL_INDEX || tree->bodies[body].mass[0] > tree->bodies[root].mass[0] ) )
				{
					root = body;
				}
			}
		}
		if ( root == B3_NULL_INDEX )
		{
			break;
		}
		tree->bodies[root].reached = true;
	}

	// the joints of the trees in their order, parents before children
	int kept = 0;
	for ( int i = 0; i < ordered; ++i )
	{
		int index = tree->order[i];
		if ( joints[index].sim != NULL )
		{
			joints[index].sim->revoluteJoint.kernTree = true;
			if ( joints[index].sim->revoluteJoint.limitSoftness > 0.0f )
			{
				// (its limit is the tree's this step: nothing of Box3D's own limit row is left to start from)
				joints[index].sim->revoluteJoint.lowerImpulse = 0.0f;
				joints[index].sim->revoluteJoint.upperImpulse = 0.0f;
			}
			tree->order[kept++] = index;
		}
	}
	tree->jointCount = kept;

	// the bodies with soft contacts that hang on no joint: trees of one body
	for ( int i = 0; i < softBodies; ++i )
	{
		float invMass;
		b3Matrix3 invI;
		int state = b3KernSoftBody( context, i, &invMass, &invI );
		if ( state != B3_NULL_INDEX )
		{
			b3KernTreeBodyOf( tree, state, invMass, invI );
		}
	}

	context->kernTree = tree;
	b3KernSolveTreesIn( context, false, true );
}

void b3KernFinishTrees( b3StepContext* context )
{
	b3KernTree* tree = (b3KernTree*)context->kernTree;
	if ( tree == NULL )
	{
		return;
	}
	b3Free( tree->order, tree->capacity * sizeof( int ) );
	b3Free( tree->bodies, tree->bodyCapacity * sizeof( b3KernTreeBody ) );
	b3Free( tree->joints, tree->capacity * sizeof( b3KernTreeJoint ) );
	b3Free( tree, sizeof( b3KernTree ) );
	context->kernTree = NULL;
}

// One solve of the trees. step == false: a sub-step's pass, the joints' rows with the speeds as they are
// (they keep the joints together while the bodies turn). step == true: once per step, before its
// sub-steps - MuJoCo's step for the bodies of the trees: from the speeds the step starts with, its own
// forces (gravity, the forces and torques applied) and the forces of the joints, of the soft contacts
// and of the joints' friction, all solved together, the speeds change once (v += dt a), and the
// sub-steps move the bodies with the new speeds (b3_kernStepIntegrated: Box3D adds no forces again).
//   A joint's friction (b3RevoluteJoint_SetFrictionLoss) is MuJoCo's frictionloss: a soft row on the
// joint's speed q' with R p = dt ( -rate q' ) - ( q'_end - q' ), |p| <= frictionLoss dt. The joint's
// speed is its rotor's, so the row is a state of the rotor: sticking, the rotor weighs
// armature + 1 / R and heads for ( 1 - rate dt ) q'; sliding, it has the full friction as a push.
static void b3KernSolveTreesIn( b3StepContext* context, bool useBias, bool step )
{
	b3KernTree* tree = (b3KernTree*)context->kernTree;
	if ( tree == NULL || tree->bodyCount == 0 )
	{
		return;
	}

	b3BodyState* states = context->states;
	b3BodyState identity = b3_identityBodyState;
	int n = tree->jointCount;
	double dt = (double)context->dt;
	bool implicit = false; // a damping that the step's last pass takes implicitly

	if ( step )
	{
		// what the step's own forces would do to every body alone
		b3Vec3 gravity = context->world->gravity;
		for ( int i = 0; i < tree->bodyCount; ++i )
		{
			b3KernTreeBody* body = tree->bodies + i;
			const b3BodyState* state = states + body->state;
			const b3BodySim* sim = context->sims + body->state;
			b3Vec3 dw = b3MulMV( sim->invInertiaWorld, sim->torque );
			body->vstar[0] = (double)state->linearVelocity.x + dt * (double)( sim->invMass * sim->force.x + sim->gravityScale * gravity.x );
			body->vstar[1] = (double)state->linearVelocity.y + dt * (double)( sim->invMass * sim->force.y + sim->gravityScale * gravity.y );
			body->vstar[2] = (double)state->linearVelocity.z + dt * (double)( sim->invMass * sim->force.z + sim->gravityScale * gravity.z );
			body->vstar[3] = (double)state->angularVelocity.x + dt * (double)dw.x;
			body->vstar[4] = (double)state->angularVelocity.y + dt * (double)dw.y;
			body->vstar[5] = (double)state->angularVelocity.z + dt * (double)dw.z;
		}
		for ( int o = 0; o < n; ++o )
		{
			b3KernTreeJoint* tj = tree->joints + tree->order[o];
			b3RevoluteJoint* joint = &tj->sim->revoluteJoint;
			tj->friction = joint->frictionLoss > 0.0f && joint->frictionSoftness > 0.0f ? joint->frictionState : 2;
			tj->frictionImpulse = 0.0;
			// the play beyond an end of its range at the step's start: a soft row there, as MuJoCo's joint limit
			// ( R f = aref - a, aref = -rate x speed - stiffness x d x distance, f >= 0 )
			tj->side = 0;
			tj->limitImpulse = 0.0;
			tj->gl = 0.0;
			tj->rl = 1.0;
			if ( joint->playUpper > joint->playLower )
			{
				double q = (double)joint->armatureSpeed - (double)joint->rotorSpeed;
				double distance = 0.0;
				if ( joint->playAngle < joint->playLower )
				{
					tj->side = 1;
					distance = (double)joint->playAngle - (double)joint->playLower;
				}
				else if ( joint->playAngle > joint->playUpper )
				{
					tj->side = -1;
					distance = (double)joint->playUpper - (double)joint->playAngle;
				}
				if ( tj->side != 0 )
				{
					double d = (double)b3KernImpedance( joint->playImpedance, (float)( -distance ) );
					double aref = -(double)joint->playRate * (double)tj->side * q - (double)joint->playStiffness * d * distance;
					tj->rl = ( 1.0 - d ) / d * (double)joint->playSoftness;
					tj->gl = q + (double)tj->side * dt * aref;
				}
			}
			tj->limit = tj->side;
			// the joint's own limit, as MuJoCo's: the rotor beyond an end of the range at the step's start
			tj->stopSide = 0;
			tj->stopImpulse = 0.0;
			tj->gs = 0.0;
			tj->rs = 1.0;
			if ( joint->enableLimit && joint->limitSoftness > 0.0f )
			{
				b3Quat quatA = joint->frameA.q;
				b3Quat quatB = joint->frameB.q;
				if ( b3DotQuat( quatA, quatB ) < 0.0f )
				{
					quatB = b3NegateQuat( quatB );
				}
				bool play = joint->playUpper > joint->playLower;
				double angle = (double)b3GetTwistAngle( b3InvMulQuat( quatA, quatB ) ) - ( play ? (double)joint->playAngle : 0.0 );
				double ws = play ? (double)joint->rotorSpeed : (double)joint->armatureSpeed;
				double distance = 0.0;
				if ( angle < (double)joint->lowerAngle )
				{
					tj->stopSide = 1;
					distance = angle - (double)joint->lowerAngle;
				}
				else if ( angle > (double)joint->upperAngle )
				{
					tj->stopSide = -1;
					distance = (double)joint->upperAngle - angle;
				}
				if ( tj->stopSide != 0 )
				{
					double d = (double)b3KernImpedance( joint->limitImpedance, (float)( -distance ) );
					double aref = -(double)joint->limitRate * (double)tj->stopSide * ws - (double)joint->limitStiffness * d * distance;
					tj->rs = ( 1.0 - d ) / d * (double)joint->limitSoftness;
					tj->gs = ws + (double)tj->stopSide * dt * aref;
				}
			}
			tj->stop = tj->stopSide;
			implicit = implicit || joint->rotorDamping > 0.0f || ( joint->playUpper > joint->playLower && joint->playDamping > 0.0f );
		}
	}

	// Which edges of the soft contacts push and which joints stick is found by trying: solve, switch
	// what is wrong, solve again (a few times at most; nothing changes before the end).
	enum
	{
		kAttempts = 12
	};
	int pass = step ? 1 : 0; // (b3KernDriveRow)
	for ( int attempt = 0;; ++attempt )
	{
	for ( int i = 0; i < tree->bodyCount; ++i )
	{
		b3KernTreeBody* body = tree->bodies + i;
		for ( int k = 0; k < 36; ++k )
		{
			body->work[k] = body->mass[k];
		}
		for ( int k = 0; k < 6; ++k )
		{
			body->rhs[k] = 0.0;
			body->dv[k] = 0.0;
		}
		if ( pass == 1 )
		{
			b3KernSoftFold( context, body->state, body->vstar, attempt == 0, body->work, body->rhs );
		}
		else if ( pass == 2 )
		{
			b3KernSoftApply( context, body->state, body->rhs );
		}
	}

	// the rows and their right-hand sides, with the speeds as they are now
	for ( int o = 0; o < n; ++o )
	{
		b3KernTreeJoint* tj = tree->joints + tree->order[o];
		b3JointSim* sim = tj->sim;
		b3RevoluteJoint* joint = &sim->revoluteJoint;
		b3BodyState* stateA = joint->indexA == B3_NULL_INDEX ? &identity : states + joint->indexA;
		b3BodyState* stateB = joint->indexB == B3_NULL_INDEX ? &identity : states + joint->indexB;

		b3Quat quatA = b3MulQuat( stateA->deltaRotation, joint->frameA.q );
		b3Quat quatB = b3MulQuat( stateB->deltaRotation, joint->frameB.q );
		if ( b3DotQuat( quatA, quatB ) < 0.0f )
		{
			quatB = b3NegateQuat( quatB );
		}
		b3Quat relQ = b3InvMulQuat( quatA, quatB );
		b3Vec3 perpX = b3MulSV( 0.5f, b3RotateVector( quatA, b3Add( b3MulSV( relQ.s, b3Vec3_axisX ), b3Cross( relQ.v, b3Vec3_axisX ) ) ) );
		b3Vec3 perpY = b3MulSV( 0.5f, b3RotateVector( quatA, b3Add( b3MulSV( relQ.s, b3Vec3_axisY ), b3Cross( relQ.v, b3Vec3_axisY ) ) ) );
		joint->perpAxisX = perpX;
		joint->perpAxisY = perpY;
		b3Vec3 axis = joint->rotationAxisZ;
		b3Vec3 rA = b3RotateVector( stateA->deltaRotation, joint->frameA.p );
		b3Vec3 rB = b3RotateVector( stateB->deltaRotation, joint->frameB.p );

		// rows for body A (sign -1) and body B (sign +1); which of them is the child is tj->sign
		double ja[36], jb[36];
		b3KernRows( -1.0, rA, perpX, perpY, axis, ja );
		b3KernRows( 1.0, rB, perpX, perpY, axis, jb );
		const double* jchild = tj->sign > 0.0 ? jb : ja;
		const double* jparent = tj->sign > 0.0 ? ja : jb;
		for ( int k = 0; k < 36; ++k )
		{
			tj->jc[k] = jchild[k];
			tj->jp[k] = jparent[k];
		}

		// C( v )
		b3Vec3 vA = stateA->linearVelocity, wA = stateA->angularVelocity;
		b3Vec3 vB = stateB->linearVelocity, wB = stateB->angularVelocity;
		if ( step )
		{
			int ia = tj->sign > 0.0 ? tj->parent : tj->child, ib = tj->sign > 0.0 ? tj->child : tj->parent;
			const double* sa = ia == B3_NULL_INDEX ? NULL : tree->bodies[ia].vstar;
			const double* sb = ib == B3_NULL_INDEX ? NULL : tree->bodies[ib].vstar;
			vA = sa == NULL ? b3Vec3_zero : B3_LITERAL( b3Vec3 ){ (float)sa[0], (float)sa[1], (float)sa[2] };
			wA = sa == NULL ? b3Vec3_zero : B3_LITERAL( b3Vec3 ){ (float)sa[3], (float)sa[4], (float)sa[5] };
			vB = sb == NULL ? b3Vec3_zero : B3_LITERAL( b3Vec3 ){ (float)sb[0], (float)sb[1], (float)sb[2] };
			wB = sb == NULL ? b3Vec3_zero : B3_LITERAL( b3Vec3 ){ (float)sb[3], (float)sb[4], (float)sb[5] };
		}
		b3Vec3 point = b3Sub( b3Sub( b3Add( vB, b3Cross( wB, rB ) ), vA ), b3Cross( wA, rA ) );
		b3Vec3 wRel = b3Sub( wB, wA );
		// the drive train behind the joint's axial row
		b3KernDriveRow( joint, tj, dt, pass );
		double c[6] = { point.x, point.y, point.z, b3Dot( wRel, perpX ), b3Dot( wRel, perpY ), (double)b3Dot( wRel, axis ) - tj->rotorSpeed };

		// Box3D's softness for the point and the alignment: G = ( impulseScale / massScale ) * the rows' own K
		double g[36];
		for ( int k = 0; k < 36; ++k )
		{
			g[k] = 0.0;
		}
		double bias[6] = { 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 };
		double soFar[6] = { joint->linearImpulse.x, joint->linearImpulse.y, joint->linearImpulse.z, joint->perpImpulse.x, joint->perpImpulse.y, 0.0 };
		if ( useBias )
		{
			b3Softness soft = sim->constraintSoftness;
			b3Vec3 separation = b3Add( b3Add( b3Sub( stateB->deltaPosition, stateA->deltaPosition ), b3Sub( rB, rA ) ), joint->deltaCenter );
			bias[0] = soft.biasRate * separation.x;
			bias[1] = soft.biasRate * separation.y;
			bias[2] = soft.biasRate * separation.z;
			bias[3] = soft.biasRate * relQ.v.x;
			bias[4] = soft.biasRate * relQ.v.y;
			if ( soft.massScale > 0.0f && soft.impulseScale > 0.0f )
			{
				double ratio = (double)soft.impulseScale / (double)soft.massScale;
				// the two bodies' own inverse mass matrices
				double wa[36], wb[36], tmp[36], ka[36], kb[36];
				for ( int k = 0; k < 36; ++k )
				{
					wa[k] = 0.0;
					wb[k] = 0.0;
				}
				wa[0] = wa[7] = wa[14] = sim->invMassA;
				wb[0] = wb[7] = wb[14] = sim->invMassB;
				const b3Matrix3* ia = &sim->invIA;
				const b3Matrix3* ib = &sim->invIB;
				wa[21] = ia->cx.x; wa[22] = ia->cy.x; wa[23] = ia->cz.x;
				wa[27] = ia->cx.y; wa[28] = ia->cy.y; wa[29] = ia->cz.y;
				wa[33] = ia->cx.z; wa[34] = ia->cy.z; wa[35] = ia->cz.z;
				wb[21] = ib->cx.x; wb[22] = ib->cy.x; wb[23] = ib->cz.x;
				wb[27] = ib->cx.y; wb[28] = ib->cy.y; wb[29] = ib->cz.y;
				wb[33] = ib->cx.z; wb[34] = ib->cy.z; wb[35] = ib->cz.z;
				b3KernMul6( ja, wa, tmp );
				b3KernMulT6( tmp, ja, ka );
				b3KernMul6( jb, wb, tmp );
				b3KernMulT6( tmp, jb, kb );
				for ( int i = 0; i < 3; ++i )
				{
					for ( int k = 0; k < 3; ++k )
					{
						g[6 * i + k] = ratio * ( ka[6 * i + k] + kb[6 * i + k] );
					}
				}
				for ( int i = 3; i < 5; ++i )
				{
					for ( int k = 3; k < 5; ++k )
					{
						g[6 * i + k] = ratio * ( ka[6 * i + k] + kb[6 * i + k] );
					}
				}
			}
		}
		for ( int i = 0; i < 6; ++i )
		{
			double s = c[i] + bias[i];
			for ( int k = 0; k < 6; ++k )
			{
				s += g[6 * i + k] * soFar[k];
			}
			tj->r[i] = -s;
		}
		// keep G and the rotor's 1 / armature for the fold: in sinv for now
		for ( int k = 0; k < 36; ++k )
		{
			tj->sinv[k] = g[k];
		}
		tj->sinv[35] += 1.0 / tj->rotorInertia;
	}

	// from the leaves to the roots: fold each joint into its parent body
	for ( int o = n - 1; o >= 0; --o )
	{
		b3KernTreeJoint* tj = tree->joints + tree->order[o];
		b3KernTreeBody* child = tree->bodies + tj->child;
		for ( int k = 0; k < 36; ++k )
		{
			child->inv[k] = child->work[k];
		}
		if ( b3KernInvert6( child->inv ) == false )
		{
			continue; // (cannot happen for real masses; the joint then gives no impulse this pass)
		}
		double s[36], tmp[36];
		b3KernMul6( tj->jc, child->inv, tj->t );
		b3KernMulT6( tj->t, tj->jc, s );
		for ( int k = 0; k < 36; ++k )
		{
			s[k] += tj->sinv[k];
		}
		for ( int i = 0; i < 6; ++i )
		{
			double v = tj->r[i];
			for ( int k = 0; k < 6; ++k )
			{
				v -= tj->t[6 * i + k] * child->rhs[k];
			}
			tj->r[i] = v;
		}
		if ( b3KernInvert6( s ) == false )
		{
			for ( int k = 0; k < 36; ++k )
			{
				s[k] = 0.0;
			}
		}
		for ( int k = 0; k < 36; ++k )
		{
			tj->sinv[k] = s[k];
		}
		if ( tj->parent != B3_NULL_INDEX )
		{
			// parent mass += Jp^T S^-1 Jp, parent rhs += Jp^T S^-1 r
			b3KernMul6( s, tj->jp, tmp ); // S^-1 Jp
			double* pm = tree->bodies[tj->parent].work;
			double* pr = tree->bodies[tj->parent].rhs;
			// (each sum over m in the same order as before, side by side; S^-1 r once, not once per i)
			double sr[6];
			for ( int m = 0; m < 6; ++m )
			{
				double v = 0.0;
				for ( int k = 0; k < 6; ++k )
				{
					v += s[6 * m + k] * tj->r[k];
				}
				sr[m] = v;
			}
			for ( int i = 0; i < 6; ++i )
			{
				double v[6] = { 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 };
				for ( int m = 0; m < 6; ++m )
				{
					double jmi = tj->jp[6 * m + i];
					for ( int k = 0; k < 6; ++k )
					{
						v[k] += jmi * tmp[6 * m + k];
					}
				}
				for ( int k = 0; k < 6; ++k )
				{
					pm[6 * i + k] += v[k];
				}
				double w = 0.0;
				for ( int m = 0; m < 6; ++m )
				{
					w += tj->jp[6 * m + i] * sr[m];
				}
				pr[i] += w;
			}
		}
	}

	// the roots move, then every joint gives its impulse and its child follows
	for ( int i = 0; i < tree->bodyCount; ++i )
	{
		b3KernTreeBody* body = tree->bodies + i;
		if ( body->parentJoint != B3_NULL_INDEX )
		{
			continue;
		}
		double inv[36];
		for ( int k = 0; k < 36; ++k )
		{
			inv[k] = body->work[k];
		}
		if ( b3KernInvert6( inv ) )
		{
			for ( int r = 0; r < 6; ++r )
			{
				double v = 0.0;
				for ( int k = 0; k < 6; ++k )
				{
					v += inv[6 * r + k] * body->rhs[k];
				}
				body->dv[r] = v;
			}
		}
	}
	for ( int o = 0; o < n; ++o )
	{
		b3KernTreeJoint* tj = tree->joints + tree->order[o];
		b3RevoluteJoint* joint = &tj->sim->revoluteJoint;
		b3KernTreeBody* child = tree->bodies + tj->child;
		double x[6], rest[6];
		for ( int i = 0; i < 6; ++i )
		{
			double v = tj->r[i];
			if ( tj->parent != B3_NULL_INDEX )
			{
				const double* pdv = tree->bodies[tj->parent].dv;
				for ( int k = 0; k < 6; ++k )
				{
					v -= tj->jp[6 * i + k] * pdv[k];
				}
			}
			rest[i] = v;
		}
		for ( int i = 0; i < 6; ++i )
		{
			double v = 0.0;
			for ( int k = 0; k < 6; ++k )
			{
				v += tj->sinv[6 * i + k] * rest[k];
			}
			x[i] = v;
		}
		// child: dv = inv ( Jc^T x + rhs )
		double f[6];
		for ( int i = 0; i < 6; ++i )
		{
			double v = child->rhs[i];
			for ( int m = 0; m < 6; ++m )
			{
				v += tj->jc[6 * m + i] * x[m];
			}
			f[i] = v;
		}
		for ( int i = 0; i < 6; ++i )
		{
			double v = 0.0;
			for ( int k = 0; k < 6; ++k )
			{
				v += child->inv[6 * i + k] * f[k];
			}
			child->dv[i] = v;
		}
		for ( int i = 0; i < 6; ++i )
		{
			tj->x[i] = x[i];
		}
	}

	if ( pass == 0 )
	{
		break;
	}
	// what the rotor and the play do with the joint's speed after the step
	for ( int o = 0; o < n; ++o )
	{
		b3KernTreeJoint* tj = tree->joints + tree->order[o];
		b3RevoluteJoint* joint = &tj->sim->revoluteJoint;
		double end = tj->rotorSpeed - tj->x[5] / tj->rotorInertia;
		tj->servoEnd = joint->playUpper > joint->playLower ? ( tj->cs - tj->x[5] ) / tj->ms : end;
		tj->playEnd = end - tj->servoEnd;
	}
	if ( pass == 2 )
	{
		break;
	}
	bool again = false;
	for ( int i = 0; i < tree->bodyCount; ++i )
	{
		again = b3KernSoftCheck( context, tree->bodies[i].state, tree->bodies[i].dv ) || again;
	}
	for ( int o = 0; o < n; ++o )
	{
		b3KernTreeJoint* tj = tree->joints + tree->order[o];
		b3RevoluteJoint* joint = &tj->sim->revoluteJoint;
		if ( tj->side != 0 )
		{
			// the limit's row pushes into the range only
			double wanted = ( tj->gl - tj->playEnd ) / tj->rl;
			bool pushes = (double)tj->side * wanted > 0.0;
			tj->limitImpulse = pushes ? wanted : 0.0;
			if ( pushes != ( tj->limit != 0 ) )
			{
				tj->limit = pushes ? tj->side : 0;
				again = true;
			}
		}
		if ( tj->stopSide != 0 )
		{
			// the joint's limit pushes into the range only
			double wanted = ( tj->gs - tj->servoEnd ) / tj->rs;
			bool pushes = (double)tj->stopSide * wanted > 0.0;
			tj->stopImpulse = pushes ? wanted : 0.0;
			if ( pushes != ( tj->stop != 0 ) )
			{
				tj->stop = pushes ? tj->stopSide : 0;
				again = true;
			}
		}
		if ( tj->friction == 2 )
		{
			tj->frictionImpulse = 0.0;
			continue;
		}
		double limit = (double)joint->frictionLoss * dt;
		double before = joint->playUpper > joint->playLower ? (double)joint->rotorSpeed : (double)joint->armatureSpeed;
		double target = ( 1.0 - (double)joint->frictionRate * dt ) * before;
		double wanted = ( target - tj->servoEnd ) / (double)joint->frictionSoftness; // what a sticking row gives there
		if ( tj->friction == 0 )
		{
			tj->frictionImpulse = wanted;
			if ( wanted > limit || wanted < -limit )
			{
				tj->friction = wanted > 0.0 ? 1 : -1;
				again = true;
			}
		}
		else
		{
			tj->frictionImpulse = (double)tj->friction * limit;
			if ( (double)tj->friction * wanted < limit )
			{
				tj->friction = 0;
				again = true;
			}
		}
	}
	if ( again && attempt + 1 < kAttempts )
	{
		continue;
	}
	// settled: what the friction, the limits and the contacts give in this step
	for ( int o = 0; o < n; ++o )
	{
		b3KernTreeJoint* tj = tree->joints + tree->order[o];
		b3RevoluteJoint* joint = &tj->sim->revoluteJoint;
		double limit = (double)joint->frictionLoss * dt;
		tj->frictionImpulse = tj->friction == 2 ? 0.0 : ( tj->frictionImpulse > limit ? limit : ( tj->frictionImpulse < -limit ? -limit : tj->frictionImpulse ) );
		if ( tj->limit == 0 )
		{
			tj->limitImpulse = 0.0;
		}
		if ( tj->stop == 0 )
		{
			tj->stopImpulse = 0.0;
		}
		// what the axial row weighs in the sub-steps: rotor and play in series, without the friction's hold
		joint->rowInertia = joint->playUpper > joint->playLower ? (float)( tj->kb * (double)joint->armature / ( (double)joint->armature + tj->kb ) ) : joint->armature;
	}
	for ( int i = 0; i < tree->bodyCount; ++i )
	{
		b3KernSoftCommit( context, tree->bodies[i].state, tree->bodies[i].dv );
	}
	if ( implicit == false )
	{
		break;
	}
	pass = 2;
	}

	if ( step )
	{
		// the step's change of speed, all at once
		for ( int o = 0; o < n; ++o )
		{
			b3KernTreeJoint* tj = tree->joints + tree->order[o];
			b3RevoluteJoint* joint = &tj->sim->revoluteJoint;
			joint->frictionImpulse = (float)tj->frictionImpulse;
			joint->frictionTorque = (float)( tj->frictionImpulse / dt );
			joint->frictionState = tj->friction == 2 ? 0 : tj->friction;
			joint->armatureSpeed = (float)( tj->rotorSpeed - tj->x[5] / tj->rotorInertia );
			joint->rotorSpeed = (float)tj->servoEnd;
			joint->limitTorque = (float)( tj->stopImpulse / dt );
			if ( joint->playUpper > joint->playLower )
			{
				// (the play's angle goes on with its new speed, once per step, as the bodies' places do)
				joint->playAngle = (float)( (double)joint->playAngle + dt * tj->playEnd );
				joint->playImpulse = (float)tj->limitImpulse;
			}
		}
		for ( int i = 0; i < tree->bodyCount; ++i )
		{
			b3KernTreeBody* body = tree->bodies + i;
			b3BodyState* state = states + body->state;
			if ( state->flags & b3_dynamicFlag )
			{
				state->linearVelocity.x = (float)( body->vstar[0] + body->dv[0] );
				state->linearVelocity.y = (float)( body->vstar[1] + body->dv[1] );
				state->linearVelocity.z = (float)( body->vstar[2] + body->dv[2] );
				state->angularVelocity.x = (float)( body->vstar[3] + body->dv[3] );
				state->angularVelocity.y = (float)( body->vstar[4] + body->dv[4] );
				state->angularVelocity.z = (float)( body->vstar[5] + body->dv[5] );
				state->flags |= b3_kernStepIntegrated;
			}
		}
		return;
	}

	for ( int o = 0; o < n; ++o )
	{
		b3KernTreeJoint* tj = tree->joints + tree->order[o];
		b3RevoluteJoint* joint = &tj->sim->revoluteJoint;
		const double* x = tj->x;
		joint->linearImpulse = b3Add( joint->linearImpulse, B3_LITERAL( b3Vec3 ){ (float)x[0], (float)x[1], (float)x[2] } );
		joint->perpImpulse.x += (float)x[3];
		joint->perpImpulse.y += (float)x[4];
		joint->armatureSpeed = (float)( tj->rotorSpeed - x[5] / tj->rotorInertia );
	}

	for ( int i = 0; i < tree->bodyCount; ++i )
	{
		b3KernTreeBody* body = tree->bodies + i;
		b3BodyState* state = states + body->state;

		if ( state->flags & b3_dynamicFlag )
		{
			state->linearVelocity.x = (float)( (double)state->linearVelocity.x + body->dv[0] );
			state->linearVelocity.y = (float)( (double)state->linearVelocity.y + body->dv[1] );
			state->linearVelocity.z = (float)( (double)state->linearVelocity.z + body->dv[2] );
			state->angularVelocity.x = (float)( (double)state->angularVelocity.x + body->dv[3] );
			state->angularVelocity.y = (float)( (double)state->angularVelocity.y + body->dv[4] );
			state->angularVelocity.z = (float)( (double)state->angularVelocity.z + body->dv[5] );
		}
	}
}

void b3KernSolveTrees( b3StepContext* context, bool useBias )
{
	b3KernSolveTreesIn( context, useBias, false );
}

// KERN: tree - a joint's friction as MuJoCo's frictionloss, solved with the trees once per step.
void b3RevoluteJoint_SetFrictionLoss( b3JointId jointId, float torque, float rate, float softness )
{
	B3_CHECK_INPUT( b3IsValidFloat( torque ) && torque >= 0.0f );
	B3_CHECK_INPUT( b3IsValidFloat( rate ) && rate >= 0.0f );
	B3_CHECK_INPUT( b3IsValidFloat( softness ) && softness >= 0.0f );
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	base->revoluteJoint.frictionLoss = torque;
	base->revoluteJoint.frictionRate = rate;
	base->revoluteJoint.frictionSoftness = softness;
}

// KERN: tree - the drive on a geared joint's rotor (see b3KernDriveRow).
void b3RevoluteJoint_SetRotorDrive( b3JointId jointId, float torque, float damping )
{
	B3_CHECK_INPUT( b3IsValidFloat( torque ) );
	B3_CHECK_INPUT( b3IsValidFloat( damping ) && damping >= 0.0f );
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	base->revoluteJoint.rotorTorque = torque;
	base->revoluteJoint.rotorDamping = damping;
}

// KERN: tree - the joint's limits as a soft row of its tree's step, as MuJoCo's joint limit (see b3KernDriveRow).
void b3RevoluteJoint_SetSoftLimit( b3JointId jointId, float stiffness, float rate, const float* impedance, float softness )
{
	B3_CHECK_INPUT( b3IsValidFloat( stiffness ) && stiffness >= 0.0f );
	B3_CHECK_INPUT( b3IsValidFloat( rate ) && rate >= 0.0f );
	B3_CHECK_INPUT( b3IsValidFloat( softness ) && softness >= 0.0f );
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	b3RevoluteJoint* joint = &base->revoluteJoint;
	joint->limitStiffness = stiffness;
	joint->limitRate = rate;
	joint->limitSoftness = softness;
	if ( impedance != NULL )
	{
		for ( int i = 0; i < 5; ++i )
		{
			joint->limitImpedance[i] = impedance[i];
		}
	}
	joint->limitTorque = 0.0f;
}

float b3RevoluteJoint_GetSoftLimitTorque( b3JointId jointId )
{
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	return base->revoluteJoint.limitTorque;
}

float b3RevoluteJoint_GetRotorSpeed( b3JointId jointId )
{
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	const b3RevoluteJoint* joint = &base->revoluteJoint;
	return joint->playUpper > joint->playLower ? joint->rotorSpeed : joint->armatureSpeed;
}

// KERN: tree - gear play between a geared joint's rotor and its link (see b3KernDriveRow). lower == upper: none.
void b3RevoluteJoint_SetPlay( b3JointId jointId, float lower, float upper, float armature, float damping, float stiffness, float rate,
							  const float* impedance, float softness )
{
	B3_CHECK_INPUT( b3IsValidFloat( lower ) && b3IsValidFloat( upper ) && lower <= upper );
	B3_CHECK_INPUT( b3IsValidFloat( armature ) && ( armature > 0.0f || lower == upper ) );
	B3_CHECK_INPUT( b3IsValidFloat( damping ) && damping >= 0.0f );
	B3_CHECK_INPUT( b3IsValidFloat( stiffness ) && stiffness >= 0.0f );
	B3_CHECK_INPUT( b3IsValidFloat( rate ) && rate >= 0.0f );
	B3_CHECK_INPUT( b3IsValidFloat( softness ) && ( softness > 0.0f || lower == upper ) );
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	b3RevoluteJoint* joint = &base->revoluteJoint;
	if ( joint->playUpper == joint->playLower )
	{
		// the rotor has turned with the joint so far
		joint->rotorSpeed = joint->armatureSpeed;
		joint->playAngle = 0.0f;
	}
	joint->playLower = lower;
	joint->playUpper = upper;
	joint->playArmature = armature;
	joint->playDamping = damping;
	joint->playStiffness = stiffness;
	joint->playRate = rate;
	joint->playSoftness = softness;
	if ( impedance != NULL )
	{
		for ( int i = 0; i < 5; ++i )
		{
			joint->playImpedance[i] = impedance[i];
		}
	}
	joint->playAngle = b3ClampFloat( joint->playAngle, lower, upper );
}

float b3RevoluteJoint_GetPlayAngle( b3JointId jointId )
{
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	return base->revoluteJoint.playAngle;
}

float b3RevoluteJoint_GetFrictionTorque( b3JointId jointId )
{
	b3JointSim* base = b3GetJointSimCheckType( jointId, b3_revoluteJoint );
	return base->revoluteJoint.frictionTorque;
}
