// SPDX-FileCopyrightText: 2025 Erin Catto
// SPDX-License-Identifier: MIT

#include "contact.h"

#include "algorithm.h"
#include "body.h"
#include "island.h"
#include "manifold.h"
#include "physics_world.h"
#include "shape.h"
#include "solver_set.h"
#include "table.h"

#include "box3d/box3d.h"

#include <float.h>  // KERN: contact points

// Contacts and determinism
// A deterministic simulation requires contacts to exist in the same order in b3Island no matter the thread count.
// The order must reproduce from run to run. This is necessary because the Gauss-Seidel constraint solver is order dependent.
//
// Creation:
// - Contacts are created using results from the broad-phase pair update
// - These results are ordered according to the order of the broad-phase move array
// - The move array is ordered according to the shape creation order using a bitset.
// - The island/shape/body order is determined by creation order
// - Logically contacts are only created for awake bodies, so they are immediately added to the awake contact array (serially)
//
// Island linking:
// - The awake contact array is built from the body-contact graph for all awake bodies in awake islands.
// - Awake contacts are solved in parallel and they generate contact state changes.
// - These state changes may link islands together using union find.
// - The state changes are ordered using a bit array that encompasses all contacts
// - As long as contacts are created in deterministic order, island link order is deterministic.
// - This keeps the order of contacts in islands deterministic

// Manifold functions should compute important results in local space to improve precision. However, this
// interface function takes two world transforms instead of a relative transform for these reasons:
//
// First:
// The anchors need to be computed relative to the shape origin in world space. This is necessary so the
// solver does not need to access static body transforms. Not even in constraint preparation. This approach
// has world space vectors yet retains precision.
//
// Second:
// b3ManifoldPoint::point is very useful for debugging and it is in world space.
//
// Third:
// The user may call the manifold functions directly and they should be easy to use and have easy to use
// results.
// typedef b3Manifold b3ManifoldFcn( const b3Shape* shapeA, b3Transform xfA, const b3Shape* shapeB, b3Transform xfB,
//								  b3ContactCache* cache );

static b3Contact* b3GetContactFullId( b3World* world, b3ContactId contactId )
{
	int id = contactId.index1 - 1;
	b3Contact* contact = b3Array_Get( world->contacts, id );
	B3_ASSERT( contact->contactId == id && contact->generation == contactId.generation );
	return contact;
}

b3ContactData b3Contact_GetData( b3ContactId contactId )
{
	b3World* world = b3GetWorld( contactId.world0 );
	b3Contact* contact = b3GetContactFullId( world, contactId );

	const b3Shape* shapeA = b3Array_Get( world->shapes, contact->shapeIdA );
	const b3Shape* shapeB = b3Array_Get( world->shapes, contact->shapeIdB );

	b3ContactData data = { 0 };
	data.contactId = contactId;
	data.shapeIdA = (b3ShapeId){
		.index1 = shapeA->id + 1,
		.world0 = contactId.world0,
		.generation = shapeA->generation,
	};
	data.shapeIdB = (b3ShapeId){
		.index1 = shapeB->id + 1,
		.world0 = contactId.world0,
		.generation = shapeB->generation,
	};

	if ( contact->manifoldCount > 0 )
	{
		data.manifolds = contact->manifolds;
		data.manifoldCount = contact->manifoldCount;
	}
	else
	{
		data.manifolds = NULL;
		data.manifoldCount = 0;
	}

	return data;
}

struct b3ContactRegister
{
	// b3ManifoldFcn* fcn;
	bool supported;
	bool primary;
};

static struct b3ContactRegister s_registers[b3_shapeTypeCount][b3_shapeTypeCount];
static bool s_initialized = false;

static void b3AddType( b3ShapeType type1, b3ShapeType type2 )
{
	B3_ASSERT( 0 <= type1 && type1 < b3_shapeTypeCount );
	B3_ASSERT( 0 <= type2 && type2 < b3_shapeTypeCount );

	s_registers[type1][type2].supported = true;
	s_registers[type1][type2].primary = true;

	if ( type1 != type2 )
	{
		s_registers[type2][type1].supported = true;
		s_registers[type2][type1].primary = false;
	}
}

void b3InitializeContactRegisters( void )
{
	if ( s_initialized == false )
	{
		b3AddType( b3_sphereShape, b3_sphereShape );
		b3AddType( b3_capsuleShape, b3_sphereShape );
		b3AddType( b3_capsuleShape, b3_capsuleShape );
		b3AddType( b3_compoundShape, b3_sphereShape );
		b3AddType( b3_compoundShape, b3_capsuleShape );
		b3AddType( b3_compoundShape, b3_hullShape );
		b3AddType( b3_hullShape, b3_sphereShape );
		b3AddType( b3_hullShape, b3_capsuleShape );
		b3AddType( b3_hullShape, b3_hullShape );
		b3AddType( b3_meshShape, b3_sphereShape );
		b3AddType( b3_meshShape, b3_capsuleShape );
		b3AddType( b3_meshShape, b3_hullShape );
		b3AddType( b3_heightShape, b3_sphereShape );
		b3AddType( b3_heightShape, b3_capsuleShape );
		b3AddType( b3_heightShape, b3_hullShape );
		s_initialized = true;
	}
}

void b3ResizeContactManifolds( b3World* world, b3Contact* contact, int count )
{
	B3_ASSERT( 0 <= count && count <= B3_MAX_MANIFOLDS );

	int oldCount = contact->manifoldCount;
	if ( oldCount != count )
	{
		// Zeroed by the allocator.
		b3FreeManifolds( world, contact->manifolds, oldCount );
		contact->manifolds = b3AllocateManifolds( world, count );
		contact->manifoldCount = count;
	}
	else if ( count > 0 )
	{
		memset( contact->manifolds, 0, count * sizeof( b3Manifold ) );
	}
}

void b3UpdateRecycledManifolds( b3Contact* contact, const b3BodySim* bodySimA, const b3BodySim* bodySimB )
{
	b3Quat dqA = b3MulQuat( bodySimA->transform.q, b3Conjugate( contact->cachedRotationA ) );
	b3Quat dqB = b3MulQuat( bodySimB->transform.q, b3Conjugate( contact->cachedRotationB ) );
	b3Matrix3 matrixA = b3MakeMatrixFromQuat( dqA );
	b3Matrix3 matrixB = b3MakeMatrixFromQuat( dqB );

	// Minimize round-off.
	b3Vec3 dc = b3SubPos( bodySimB->center, bodySimA->center );

	int manifoldCount = contact->manifoldCount;
	b3Manifold* manifolds = contact->manifolds;
	for ( int manifoldIndex = 0; manifoldIndex < manifoldCount; ++manifoldIndex )
	{
		b3Manifold* manifold = manifolds + manifoldIndex;
		b3Vec3 normal = manifold->normal;

		int pointCount = manifold->pointCount;
		for ( int pointIndex = 0; pointIndex < pointCount; ++pointIndex )
		{
			// Keep anchors but update separation, same as sub-stepping. This eliminates jitter.
			b3ManifoldPoint* mp = manifold->points + pointIndex;
			b3Vec3 rA = b3MulMV( matrixA, mp->anchorA );
			b3Vec3 rB = b3MulMV( matrixB, mp->anchorB );
			b3Vec3 dp = b3Add( dc, b3Sub( rB, rA ) );
			mp->separation = mp->baseSeparation + b3Dot( dp, normal );
			mp->normalVelocity = 0.0f;
			mp->persisted = true;
		}
	}
}

void b3PrepareRecycledContact( b3Contact* contact, const b3BodySim* awakeSims, const b3BodySim* staticSims )
{
	if ( ( contact->flags & b3_simRecycled ) == 0 )
	{
		return;
	}

	// Contacts in the constraint graph only have awake and static bodies.
	int encodedA = contact->encodedBodySimA;
	int encodedB = contact->encodedBodySimB;
	B3_ASSERT( encodedA >= 0 || b3IsStaticSimIndex( encodedA ) );
	B3_ASSERT( encodedB >= 0 || b3IsStaticSimIndex( encodedB ) );
	const b3BodySim* bodySimA = encodedA >= 0 ? awakeSims + encodedA : staticSims - encodedA - 2;
	const b3BodySim* bodySimB = encodedB >= 0 ? awakeSims + encodedB : staticSims - encodedB - 2;

	b3UpdateRecycledManifolds( contact, bodySimA, bodySimB );
	contact->flags &= ~b3_simRecycled;
}

void b3CreateContact( b3World* world, b3Shape* shapeA, b3Shape* shapeB, int childIndex )
{
	b3ShapeType typeA = shapeA->type;
	b3ShapeType typeB = shapeB->type;

	B3_ASSERT( 0 <= typeA && typeA < b3_shapeTypeCount );
	B3_ASSERT( 0 <= typeB && typeB < b3_shapeTypeCount );

	if ( s_registers[typeA][typeB].supported == false )
	{
		// For example, no mesh vs mesh collision
		return;
	}

	if ( s_registers[typeA][typeB].primary == false )
	{
		// flip order
		b3CreateContact( world, shapeB, shapeA, childIndex );
		return;
	}

	b3Body* bodyA = b3Array_Get( world->bodies, shapeA->bodyId );
	b3Body* bodyB = b3Array_Get( world->bodies, shapeB->bodyId );

	B3_ASSERT( bodyA->setIndex != b3_disabledSet && bodyB->setIndex != b3_disabledSet );
	B3_ASSERT( bodyA->setIndex != b3_staticSet || bodyB->setIndex != b3_staticSet );

	int setIndex;
	if ( bodyA->setIndex == b3_awakeSet || bodyB->setIndex == b3_awakeSet )
	{
		setIndex = b3_awakeSet;
	}
	else
	{
		// sleeping and non-touching contacts live in the disabled set
		// later if this set is found to be touching then the sleeping
		// islands will be linked and the contact moved to the merged island

		// This is possible if a shape moves slightly then falls asleep
		setIndex = b3_disabledSet;
	}

	b3SolverSet* set = b3GetFixedSolverSet( world, setIndex );

	// Create contact key and contact
	int contactId = b3AllocId( &world->contactIdPool );
	if ( contactId == world->contacts.count )
	{
		b3Contact emptyContact = { 0 };
		b3Array_Push( world->contacts, emptyContact );
	}

	int shapeIdA = shapeA->id;
	int shapeIdB = shapeB->id;

	b3Contact* contact = b3Array_Get( world->contacts, contactId );
	int generation = contact->generation;
	*contact = (b3Contact){ 0 };
	contact->contactId = contactId;
	contact->generation = generation + 1;
	contact->setIndex = setIndex;
	contact->colorIndex = B3_NULL_INDEX;
	contact->localIndex = set->contactIndices.count;
	contact->islandId = B3_NULL_INDEX;
	contact->islandIndex = B3_NULL_INDEX;
	contact->shapeIdA = shapeIdA;
	contact->shapeIdB = shapeIdB;
	contact->childIndex = childIndex;
	contact->encodedBodySimA = b3EncodeBodySimIndex( bodyA );
	contact->encodedBodySimB = b3EncodeBodySimIndex( bodyB );

	if ( shapeA->type == b3_meshShape || shapeA->type == b3_heightShape )
	{
		contact->flags |= b3_simMeshContact;
	}
	else if ( shapeA->type == b3_compoundShape )
	{
		b3ChildShape child = b3GetCompoundChild( shapeA->compound, childIndex );
		if ( child.type == b3_meshShape )
		{
			contact->flags |= b3_simMeshContact;
		}
	}

	// todo impose these restrictions to make life easier
	B3_ASSERT( shapeB->type == b3_sphereShape || shapeB->type == b3_capsuleShape || shapeB->type == b3_hullShape );
	// B3_ASSERT( bodyB->type != b3_staticBody );

	// Is either body static?
	// Note: it is possible to have a dynamic mesh collide with a static convex shape. Maybe I should disallow this.
	if ( bodyA->type == b3_staticBody || bodyB->type == b3_staticBody )
	{
		contact->flags |= b3_contactStaticFlag;
	}

	B3_ASSERT( shapeA->sensorIndex == B3_NULL_INDEX && shapeB->sensorIndex == B3_NULL_INDEX );

	if ( ( shapeA->flags & b3_enableContactEvents ) || ( shapeB->flags & b3_enableContactEvents ) )
	{
		contact->flags |= b3_contactEnableContactEvents;
	}

	if ( ( shapeA->flags & b3_enableSpeculative ) && ( shapeB->flags & b3_enableSpeculative ) )
	{
		contact->flags |= b3_enableSpeculativePoints;
	}

	// Disabling speculative collision also disables recycling.
	// KERN: contact points - a shape with contact points of its own finds them anew in every step (b3KernPointManifold)
	if ( ( bodyA->flags & b3_enableContactRecycling ) != 0 && ( bodyB->flags & b3_enableContactRecycling ) != 0 &&
		 ( contact->flags & b3_enableSpeculativePoints ) != 0 && shapeA->contactPoints == NULL && shapeB->contactPoints == NULL )
	{
		contact->flags |= b3_contactRecycleFlag;
	}

	// Connect to body A
	{
		contact->edges[0].bodyId = shapeA->bodyId;
		contact->edges[0].prevKey = B3_NULL_INDEX;
		contact->edges[0].nextKey = bodyA->headContactKey;

		int keyA = ( contactId << 1 ) | 0;
		int headContactKey = bodyA->headContactKey;
		if ( headContactKey != B3_NULL_INDEX )
		{
			b3Contact* headContact = b3Array_Get( world->contacts, headContactKey >> 1 );
			headContact->edges[headContactKey & 1].prevKey = keyA;
		}
		bodyA->headContactKey = keyA;
		bodyA->contactCount += 1;
	}

	// Connect to body B
	{
		contact->edges[1].bodyId = shapeB->bodyId;
		contact->edges[1].prevKey = B3_NULL_INDEX;
		contact->edges[1].nextKey = bodyB->headContactKey;

		int keyB = ( contactId << 1 ) | 1;
		int headContactKey = bodyB->headContactKey;
		if ( bodyB->headContactKey != B3_NULL_INDEX )
		{
			b3Contact* headContact = b3Array_Get( world->contacts, headContactKey >> 1 );
			headContact->edges[headContactKey & 1].prevKey = keyB;
		}
		bodyB->headContactKey = keyB;
		bodyB->contactCount += 1;
	}

	// Add to pair set for fast lookup
	uint64_t pairKey = b3ShapePairKey( shapeIdA, shapeIdB, childIndex );
	b3AddKey( &world->broadPhase.pairSet, pairKey );

	// Contacts are created as non-touching. Later if they are found to be touching
	// they will link islands and be moved into the constraint graph.
	b3Array_Push( set->contactIndices, contactId );

	float radiusA = 0.0f;
	if ( typeA == b3_sphereShape )
	{
		radiusA = shapeA->sphere.radius;
	}
	else if ( typeA == b3_capsuleShape )
	{
		radiusA = shapeA->capsule.radius;
	}

	float radiusB = 0.0f;
	if ( typeB == b3_sphereShape )
	{
		radiusB = shapeB->sphere.radius;
	}
	else if ( typeB == b3_capsuleShape )
	{
		radiusB = shapeB->capsule.radius;
	}

	float maxRadius = b3MaxFloat( radiusA, radiusB );

	// Assuming the rolling resistance doesn't change
	contact->rollingResistance =
		b3MaxFloat( b3GetShapeMaterials( shapeA )[0].rollingResistance, b3GetShapeMaterials( shapeB )[0].rollingResistance ) *
		maxRadius;

	if ( ( shapeA->flags & b3_enablePreSolveEvents ) || ( shapeB->flags & b3_enablePreSolveEvents ) )
	{
		contact->flags |= b3_simEnablePreSolveEvents;
	}
}

// A contact is destroyed when:
// - broad-phase proxies stop overlapping
// - a body is destroyed
// - a body is disabled
// - a body changes type from dynamic to kinematic or static
// - a shape is destroyed
// - contact filtering is modified
void b3DestroyContact( b3World* world, b3Contact* contact, bool wakeBodies )
{
	// Remove pair from set
	uint64_t pairKey = b3ShapePairKey( contact->shapeIdA, contact->shapeIdB, contact->childIndex );
	b3RemoveKey( &world->broadPhase.pairSet, pairKey );

	b3ResizeContactManifolds( world, contact, 0 );

	b3ContactEdge* edgeA = contact->edges + 0;
	b3ContactEdge* edgeB = contact->edges + 1;

	int bodyIdA = edgeA->bodyId;
	int bodyIdB = edgeB->bodyId;
	b3Body* bodyA = b3Array_Get( world->bodies, bodyIdA );
	b3Body* bodyB = b3Array_Get( world->bodies, bodyIdB );

	uint32_t flags = contact->flags;
	bool touching = ( flags & b3_contactTouchingFlag ) != 0;

	// End touch event
	if ( touching && ( flags & b3_contactEnableContactEvents ) != 0 )
	{
		uint16_t worldId = world->worldId;
		const b3Shape* shapeA = b3Array_Get( world->shapes, contact->shapeIdA );
		const b3Shape* shapeB = b3Array_Get( world->shapes, contact->shapeIdB );
		b3ShapeId shapeIdA = { shapeA->id + 1, worldId, shapeA->generation };
		b3ShapeId shapeIdB = { shapeB->id + 1, worldId, shapeB->generation };

		b3ContactId contactId = {
			.index1 = contact->contactId + 1,
			.world0 = world->worldId,
			.padding = 0,
			.generation = contact->generation,
		};

		b3ContactEndTouchEvent event = {
			.shapeIdA = shapeIdA,
			.shapeIdB = shapeIdB,
			.contactId = contactId,
		};

		b3Array_Push( world->contactEndEvents[world->endEventArrayIndex], event );
	}

	// Remove from body A
	if ( edgeA->prevKey != B3_NULL_INDEX )
	{
		b3Contact* prevContact = b3Array_Get( world->contacts, edgeA->prevKey >> 1 );
		b3ContactEdge* prevEdge = prevContact->edges + ( edgeA->prevKey & 1 );
		prevEdge->nextKey = edgeA->nextKey;
	}

	if ( edgeA->nextKey != B3_NULL_INDEX )
	{
		b3Contact* nextContact = b3Array_Get( world->contacts, edgeA->nextKey >> 1 );
		b3ContactEdge* nextEdge = nextContact->edges + ( edgeA->nextKey & 1 );
		nextEdge->prevKey = edgeA->prevKey;
	}

	int contactId = contact->contactId;

	int edgeKeyA = ( contactId << 1 ) | 0;
	if ( bodyA->headContactKey == edgeKeyA )
	{
		bodyA->headContactKey = edgeA->nextKey;
	}

	bodyA->contactCount -= 1;

	// Remove from body B
	if ( edgeB->prevKey != B3_NULL_INDEX )
	{
		b3Contact* prevContact = b3Array_Get( world->contacts, edgeB->prevKey >> 1 );
		b3ContactEdge* prevEdge = prevContact->edges + ( edgeB->prevKey & 1 );
		prevEdge->nextKey = edgeB->nextKey;
	}

	if ( edgeB->nextKey != B3_NULL_INDEX )
	{
		b3Contact* nextContact = b3Array_Get( world->contacts, edgeB->nextKey >> 1 );
		b3ContactEdge* nextEdge = nextContact->edges + ( edgeB->nextKey & 1 );
		nextEdge->prevKey = edgeB->prevKey;
	}

	int edgeKeyB = ( contactId << 1 ) | 1;
	if ( bodyB->headContactKey == edgeKeyB )
	{
		bodyB->headContactKey = edgeB->nextKey;
	}

	bodyB->contactCount -= 1;

	if ( contact->flags & b3_simMeshContact )
	{
		b3Array_Destroy( contact->meshContact.triangleCache );
	}

	// Remove contact from the array that owns it
	if ( contact->islandId != B3_NULL_INDEX )
	{
		b3UnlinkContact( world, contact );
	}

	if ( contact->colorIndex != B3_NULL_INDEX )
	{
		// contact is an active constraint
		B3_ASSERT( contact->setIndex == b3_awakeSet );
		bool meshContact = contact->flags & b3_simMeshContact;
		b3RemoveContactFromGraph( world, bodyIdA, bodyIdB, contact->colorIndex, contact->localIndex, meshContact );
	}
	else
	{
		// contact is non-touching or is sleeping or is a sensor
		B3_ASSERT( contact->setIndex != b3_awakeSet || ( contact->flags & b3_contactTouchingFlag ) == 0 );
		b3SolverSet* set = b3GetSolverSet( world, contact->setIndex );

		int localIndex = contact->localIndex;
		int movedIndex = b3Array_RemoveSwap( set->contactIndices, localIndex );
		if ( movedIndex != B3_NULL_INDEX )
		{
			int movedContactIndex = set->contactIndices.data[localIndex];
			b3Contact* movedContact = b3Array_Get( world->contacts, movedContactIndex );
			movedContact->localIndex = localIndex;
		}
	}

	// Free contact and id (preserve generation)
	contact->contactId = B3_NULL_INDEX;
	contact->setIndex = B3_NULL_INDEX;
	contact->colorIndex = B3_NULL_INDEX;
	contact->localIndex = B3_NULL_INDEX;
	b3FreeId( &world->contactIdPool, contactId );

	if ( wakeBodies && touching )
	{
		b3WakeBody( world, bodyA );
		b3WakeBody( world, bodyB );
	}
}

// KERN: contact points (b3Shape_SetContactPoints). A hull with contact points of its own, against a face of
// the other hull: the manifold MuJoCo makes for a mesh on a plane. With band 0 MuJoCo's own rule
// (mjc_PlaneConvex): its first point is the point deepest below the face, found by climbing along the
// edges from point 0: from the current point to the best of its neighbours, until no neighbour is
// deeper. Up to two more points are taken from that point's neighbours, in their order: those below the
// face and at least `spacing` away from the first contact. With band > 0 the rule of MuJoCo Warp
// (plane_convex), the simulator robots are trained in: b3KernWarpPoints. A contact is the middle between
// the point and the face. Left as it is: a manifold that is not a face contact on the other hull, or
// whose first point is not over that face.
// KERN: contact points - MuJoCo Warp's rule for a mesh on a plane (mujoco_warp 3.7.0.1, collision_primitive.py,
// plane_convex, the branch for a mesh with an edge graph). The depth of a point is how far it is below the
// face (support). Every search climbs along the edges: in a round, of the neighbours of the point the
// round starts at (in their order), the first that beats the best so far becomes the point; the search
// ends when a round does not move. a: the deepest point (a climb from point 0, then a climb among the
// points within `band` below the deepest and below the face, from there). b: the point furthest from a,
// c: the point furthest from the line a-b, d: the point furthest from the lines a-c and b-c; each a
// climb from the point before, among the points within the band. Warp gives the points it passes over a
// score 10^6 lower (wp.where(..., -1e6)): at the size of a robot's sole that never wins, it is left out
// here. The contacts are the distinct points among d, c, b, a, in that order (at most four).
static int b3KernWarpPoints( const b3KernContactPoints* own, double nx, double ny, double nz, double offset, float band,
							 int* indices )
{
	const b3Vec3* points = own->points;
	// support: depth below the face, in float as Warp has it
	#define B3_KERN_SUPPORT( k ) ( (float)( offset - ( nx * points[k].x + ny * points[k].y + nz * points[k].z ) ) )

	// the deepest point: from point 0, its neighbours first (Warp does not score point 0 itself)
	float best = -FLT_MAX;
	int at = 0;
	for ( ;; )
	{
		int from = at;
		for ( int i = own->edgeStart[from]; own->edges[i] >= 0; ++i )
		{
			int k = own->edges[i];
			float s = B3_KERN_SUPPORT( k );
			if ( s > best )
			{
				best = s;
				at = k;
			}
		}
		if ( at == from )
		{
			break;
		}
	}
	float threshold = b3MaxFloat( 0.0f, best - band );

	// a: the deepest of the points in the band, climbing from there
	float score = -FLT_MAX;
	for ( ;; )
	{
		int from = at;
		for ( int i = own->edgeStart[from]; own->edges[i] >= 0; ++i )
		{
			int k = own->edges[i];
			float s = B3_KERN_SUPPORT( k );
			if ( s > threshold && s > score )
			{
				score = s;
				at = k;
			}
		}
		if ( at == from )
		{
			break;
		}
	}
	indices[0] = at;
	b3Vec3 a = points[at];

	// b: furthest from a
	score = -FLT_MAX;
	for ( ;; )
	{
		int from = at;
		for ( int i = own->edgeStart[from]; own->edges[i] >= 0; ++i )
		{
			int k = own->edges[i];
			float s = b3LengthSquared( b3Sub( a, points[k] ) );
			if ( B3_KERN_SUPPORT( k ) > threshold && s > score )
			{
				score = s;
				at = k;
			}
		}
		if ( at == from )
		{
			break;
		}
	}
	indices[1] = at;
	b3Vec3 b = points[at];

	// c: furthest from the line a-b
	b3Vec3 n = { (float)nx, (float)ny, (float)nz };
	b3Vec3 ab = b3Cross( n, b3Sub( a, b ) );
	score = -FLT_MAX;
	for ( ;; )
	{
		int from = at;
		for ( int i = own->edgeStart[from]; own->edges[i] >= 0; ++i )
		{
			int k = own->edges[i];
			float s = b3AbsFloat( b3Dot( b3Sub( a, points[k] ), ab ) );
			if ( B3_KERN_SUPPORT( k ) > threshold && s > score )
			{
				score = s;
				at = k;
			}
		}
		if ( at == from )
		{
			break;
		}
	}
	indices[2] = at;
	b3Vec3 c = points[at];

	// d: furthest from the lines a-c and b-c
	b3Vec3 ac = b3Cross( n, b3Sub( a, c ) );
	b3Vec3 bc = b3Cross( n, b3Sub( b, c ) );
	score = -FLT_MAX;
	for ( ;; )
	{
		int from = at;
		for ( int i = own->edgeStart[from]; own->edges[i] >= 0; ++i )
		{
			int k = own->edges[i];
			float s = b3AbsFloat( b3Dot( b3Sub( a, points[k] ), ac ) ) + b3AbsFloat( b3Dot( b3Sub( b, points[k] ), bc ) );
			if ( B3_KERN_SUPPORT( k ) > threshold && s > score )
			{
				score = s;
				at = k;
			}
		}
		if ( at == from )
		{
			break;
		}
	}
	indices[3] = at;
	#undef B3_KERN_SUPPORT

	// the distinct ones, d first
	int found[4];
	int count = 0;
	for ( int i = 3; i >= 0; --i )
	{
		bool earlier = false;
		for ( int j = 0; j < i; ++j )
		{
			earlier = earlier || indices[j] == indices[i];
		}
		if ( !earlier )
		{
			found[count++] = indices[i];
		}
	}
	for ( int i = 0; i < count; ++i )
	{
		indices[i] = found[i];
	}
	return count;
}

static void b3KernPointManifold( b3LocalManifold* manifold, int capacity, const b3Shape* shapeA, const b3Shape* shapeB,
								 b3Transform xfBtoA )
{
	const b3KernContactPoints* own = NULL;
	const b3HullData* ground = NULL;
	bool ownIsA = false;
	if ( shapeA->contactPoints != NULL && shapeB->contactPoints == NULL )
	{
		own = shapeA->contactPoints;
		ground = shapeB->hull;
		ownIsA = true;
	}
	else if ( shapeB->contactPoints != NULL && shapeA->contactPoints == NULL )
	{
		own = shapeB->contactPoints;
		ground = shapeA->hull;
	}
	else
	{
		return;
	}

	// The face of the ground the manifold stands on, in the ground's frame (the manifold's normal goes from A to B)
	b3Vec3 toward = ownIsA ? b3InvRotateVector( xfBtoA.q, b3Neg( manifold->normal ) ) : manifold->normal;
	const b3Plane* planes = b3GetHullPlanes( ground );
	int face = B3_NULL_INDEX;
	float best = 0.99f;
	for ( int i = 0; i < ground->faceCount; ++i )
	{
		float d = b3Dot( planes[i].normal, toward );
		if ( d > best )
		{
			best = d;
			face = i;
		}
	}
	if ( face == B3_NULL_INDEX )
	{
		return;
	}

	// That face as a plane in the frame of the points: height( v ) = normal . v - offset
	b3Vec3 normal;
	float offset;
	if ( ownIsA )
	{
		normal = b3RotateVector( xfBtoA.q, planes[face].normal );
		offset = planes[face].offset + b3Dot( normal, xfBtoA.p );
	}
	else
	{
		normal = b3InvRotateVector( xfBtoA.q, planes[face].normal );
		offset = planes[face].offset - b3Dot( planes[face].normal, xfBtoA.p );
	}

	const b3Vec3* points = own->points;
	double nx = normal.x, ny = normal.y, nz = normal.z;
	int indices[4] = { 0, 0, 0, 0 };
	float heights[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	int count = 0, deepest = 0;
	if ( own->band > 0.0f )
	{
		// MuJoCo Warp's rule; its deepest point is the last of them
		count = b3KernWarpPoints( own, nx, ny, nz, offset, own->band, indices );
		deepest = indices[count - 1];
		if ( count > capacity )
		{
			// (Box3D holds four points, Warp gives at most four: not reached)
			indices[0] = deepest;
			count = 1;
		}
		for ( int i = 0; i < count; ++i )
		{
			const b3Vec3 q = points[indices[i]];
			heights[i] = (float)( nx * q.x + ny * q.y + nz * q.z - (double)offset );
		}
	}
	else
	{
		// The deepest point, MuJoCo's way (mjccd_support for a mesh with a graph, as mjc_PlaneConvex calls
		// it): from point 0 along the edges, in double, a strict comparison, the neighbours in their order
		double depth = -( nx * points[0].x + ny * points[0].y + nz * points[0].z );
		bool change = true;
		while ( change )
		{
			change = false;
			for ( int i = own->edgeStart[deepest]; own->edges[i] >= 0; ++i )
			{
				int index = own->edges[i];
				double d = -( nx * points[index].x + ny * points[index].y + nz * points[index].z );
				if ( d > depth )
				{
					depth = d;
					deepest = index;
					change = true;
				}
			}
		}
		indices[0] = deepest;
		heights[0] = (float)( -depth - (double)offset );
		count = 1;
	}

	const b3Vec3 bottom = points[deepest];
	float height = (float)( nx * bottom.x + ny * bottom.y + nz * bottom.z - (double)offset );
	if ( height > B3_SPECULATIVE_DISTANCE )
	{
		manifold->pointCount = 0;
		return;
	}

	b3Vec3 first = b3MulSub( bottom, 0.5f * height, normal );

	// Is the first contact over the face (inside the ground's other faces)?
	b3Vec3 onGround = ownIsA ? b3InvTransformPoint( xfBtoA, first ) : b3TransformPoint( xfBtoA, first );
	for ( int i = 0; i < ground->faceCount; ++i )
	{
		if ( i != face && b3Dot( planes[i].normal, onGround ) - planes[i].offset > 0.0f )
		{
			return;
		}
	}

	if ( own->band <= 0.0f )
	{
		int limit = capacity < 3 ? capacity : 3;
		for ( int i = own->edgeStart[deepest]; own->edges[i] >= 0 && count < limit; ++i )
		{
			int index = own->edges[i];
			float h = (float)( nx * points[index].x + ny * points[index].y + nz * points[index].z - (double)offset );
			if ( h < 0.0f && b3Distance( points[index], first ) >= own->spacing )
			{
				indices[count] = index;
				heights[count] = h;
				count += 1;
			}
		}
	}

	manifold->normal = ownIsA ? b3Neg( normal ) : planes[face].normal;
	manifold->pointCount = count;
	for ( int i = 0; i < count; ++i )
	{
		b3LocalManifoldPoint* point = manifold->points + i;
		b3Vec3 middle = b3MulSub( points[indices[i]], 0.5f * heights[i], normal );
		point->point = ownIsA ? middle : b3TransformPoint( xfBtoA, middle );
		point->separation = heights[i];
		point->pair = B3_LITERAL( b3FeaturePair ){ 0xC0, (uint8_t)( indices[i] >> 8 ), (uint8_t)( indices[i] >> 16 ), (uint8_t)indices[i] };
		point->triangleIndex = B3_NULL_INDEX;
		point->triangleFeature = b3_featureNone;
		point->meshFlags = 0;
	}
}

static bool b3ComputeConvexManifold( b3World* world, int workerIndex, b3Contact* contact, const b3Shape* shapeA,
									 const b3WorldTransform* xfA, const b3Shape* shapeB, const b3WorldTransform* xfB,
									 const b3Arena* parentArena )
{
	// Local copy so the allocations are released on return
	b3Arena arena = *parentArena;

	b3ShapeType typeA = shapeA->type;
	b3ShapeType typeB = shapeB->type;

	b3ContactCache* cache = &contact->convexContact.cache;

	int pointCapacity = B3_MAX_MANIFOLD_POINTS;
	b3LocalManifoldPoint* pointBuffer = (b3LocalManifoldPoint*)b3Bump( &arena, pointCapacity * sizeof( b3LocalManifoldPoint ) );

	b3LocalManifold geomManifold = { 0 };
	geomManifold.points = pointBuffer;

	b3Transform transformBtoA = b3InvMulWorldTransforms( *xfA, *xfB );

	if ( typeA == b3_sphereShape )
	{
		B3_ASSERT( typeB == b3_sphereShape );
		b3CollideSpheres( &geomManifold, pointCapacity, &shapeA->sphere, &shapeB->sphere, transformBtoA );
	}
	else if ( typeA == b3_capsuleShape )
	{
		if ( typeB == b3_sphereShape )
		{
			b3CollideCapsuleAndSphere( &geomManifold, pointCapacity, &shapeA->capsule, &shapeB->sphere, transformBtoA );
		}
		else
		{
			B3_ASSERT( typeB == b3_capsuleShape );
			b3CollideCapsules( &geomManifold, pointCapacity, &shapeA->capsule, &shapeB->capsule, transformBtoA );
		}
	}
	else
	{
		B3_ASSERT( typeA == b3_hullShape );

		if ( typeB == b3_sphereShape )
		{
			b3CollideHullAndSphere( &geomManifold, pointCapacity, shapeA->hull, &shapeB->sphere, transformBtoA,
									&cache->simplexCache );
		}
		else if ( typeB == b3_capsuleShape )
		{
			b3CollideHullAndCapsule( &geomManifold, pointCapacity, shapeA->hull, &shapeB->capsule, transformBtoA,
									 &cache->simplexCache );
		}
		else
		{
			B3_ASSERT( typeB == b3_hullShape );
			b3CollideHullsAtWidth( &geomManifold, pointCapacity, shapeA->hull, shapeB->hull, transformBtoA, &cache->satCache,
								   world->simdWidth );
			world->taskContexts.data[workerIndex].satCallCount += 1;
			world->taskContexts.data[workerIndex].satCacheHitCount += cache->satCache.hit;
			if ( geomManifold.pointCount > 0 && ( shapeA->contactPoints != NULL || shapeB->contactPoints != NULL ) )
			{
				b3KernPointManifold( &geomManifold, pointCapacity, shapeA, shapeB, transformBtoA );  // KERN: contact points
			}
		}
	}

	if ( geomManifold.pointCount == 0 )
	{
		// Avoid the call in the common case of no manifold. This path is hot for non-touching contacts.
		if ( contact->manifoldCount > 0 )
		{
			b3ResizeContactManifolds( world, contact, 0 );
		}
		return false;
	}

	b3ManifoldPoint oldPoints[B3_MAX_MANIFOLD_POINTS];
	int oldCount = 0;

	B3_ASSERT( contact->manifoldCount <= 1 );
	if ( contact->manifoldCount == 0 )
	{
		b3ResizeContactManifolds( world, contact, 1 );
	}
	else
	{
		const b3Manifold* oldManifold = contact->manifolds;
		oldCount = oldManifold->pointCount;
		memcpy( oldPoints, oldManifold->points, oldCount * sizeof( b3ManifoldPoint ) );
	}

	b3Manifold* manifold = contact->manifolds;
	B3_ASSERT( 0 < geomManifold.pointCount && geomManifold.pointCount <= B3_MAX_MANIFOLD_POINTS );
	manifold->pointCount = geomManifold.pointCount;

	b3Matrix3 matrixA = b3MakeMatrixFromQuat( xfA->q );
	manifold->normal = b3MulMV( matrixA, geomManifold.normal );

	// Store point data in contact
	for ( int i = 0; i < geomManifold.pointCount; ++i )
	{
		const b3LocalManifoldPoint* source = geomManifold.points + i;
		b3ManifoldPoint* target = manifold->points + i;

		// Contact points are computed in frame A
		target->anchorA = b3MulMV( matrixA, source->point );
		target->anchorB = b3Add( target->anchorA, b3SubPos( xfA->p, xfB->p ) );
		target->separation = source->separation;
		target->featureId = b3MakeFeatureId( source->pair );
		target->triangleIndex = B3_NULL_INDEX;
		target->triangleFeature = b3_featureNone;
		target->meshFlags = 0;
		target->normalVelocity = 0.0f;
	}

	// Copy impulses from old points
	for ( int i = 0; i < geomManifold.pointCount; ++i )
	{
		b3ManifoldPoint* pt2 = manifold->points + i;
		pt2->totalNormalImpulse = 0.0f;
		pt2->persisted = false;

		for ( int j = 0; j < oldCount; ++j )
		{
			b3ManifoldPoint* pt1 = oldPoints + j;

			if ( pt2->featureId == pt1->featureId )
			{
				pt2->normalImpulse = pt1->normalImpulse;
				pt2->persisted = true;

				// claimed
				pt1->featureId = UINT32_MAX;

				break;
			}
		}

		if ( pt2->persisted == false )
		{
			pt2->normalImpulse = 0.0f;
		}
	}

	return true;
}

static bool b3UpdateConvexContact( b3World* world, int workerIndex, b3Contact* contact, b3Shape* shapeA,
								   const b3WorldTransform* xfA, b3Shape* shapeB, const b3WorldTransform* xfB, bool flip,
								   const b3Arena* arena )
{
	// Compute new manifold
	bool touching = b3ComputeConvexManifold( world, workerIndex, contact, shapeA, xfA, shapeB, xfB, arena );

	if ( touching == false )
	{
		B3_ASSERT( contact->manifolds == NULL && contact->manifoldCount == 0 );
		return false;
	}

	B3_ASSERT( contact->manifoldCount == 1 );

	if ( flip )
	{
		// Not flipping the feature ids because they just need to match and flipping is consistent.
		b3Manifold* manifold = contact->manifolds;
		manifold->normal = b3Neg( manifold->normal );
		int pointCount = manifold->pointCount;
		for ( int i = 0; i < pointCount; ++i )
		{
			b3ManifoldPoint* mp = manifold->points + i;
			B3_SWAP( mp->anchorA, mp->anchorB );
		}
	}

	const b3SurfaceMaterial* materialA = b3GetShapeMaterials( shapeA );
	const b3SurfaceMaterial* materialB = b3GetShapeMaterials( shapeB );

	// Keep these updated in case the values on the shapes are modified
	contact->friction =
		world->frictionCallback( materialA->friction, materialA->userMaterialId, materialB->friction, materialB->userMaterialId );
	contact->restitution = world->restitutionCallback( materialA->restitution, materialA->userMaterialId, materialB->restitution,
													   materialB->userMaterialId );

	{
		// KERN: soft contact - the two bodies' inverse weights add up; the law of the first shape that has one.
		// It holds against the static or kinematic world and where both shapes have it (the robot and itself).
		// Against a dynamic body without it - a light thing the robot pushes or grips, moving in Box3D's
		// sub-steps - the contact is Box3D's own (with the soft rows a beak's frame closing on a sock went
		// through it).
		const b3Body* bodyA = b3Array_Get( world->bodies, shapeA->bodyId );
		const b3Body* bodyB = b3Array_Get( world->bodies, shapeB->bodyId );
		bool firmA = shapeA->softMass > 0.0f || bodyA->type != b3_dynamicBody;
		bool firmB = shapeB->softMass > 0.0f || bodyB->type != b3_dynamicBody;
		const b3Shape* soft = shapeA->softMass > 0.0f ? shapeA : shapeB;
		contact->softMass = firmA && firmB ? b3KernSeries( shapeA->softMass, shapeB->softMass ) : 0.0f;
		contact->softStiffness = soft->softStiffness;
		contact->softDamping = soft->softDamping;
		memcpy( contact->softImpedance, soft->softImpedance, sizeof( contact->softImpedance ) );
	}

	if ( materialA->rollingResistance > 0.0f || materialB->rollingResistance > 0.0f )
	{
		b3ShapeType typeA = shapeA->type;
		b3ShapeType typeB = shapeB->type;

		float radiusA = 0.0f;
		if ( typeA == b3_sphereShape )
		{
			radiusA = shapeA->sphere.radius;
		}
		else if ( typeA == b3_capsuleShape )
		{
			radiusA = shapeA->capsule.radius;
		}
		else if ( typeA == b3_hullShape )
		{
			radiusA = 0.25f * shapeA->hull->innerRadius;
		}

		float radiusB = 0.0f;
		if ( typeB == b3_sphereShape )
		{
			radiusB = shapeB->sphere.radius;
		}
		else if ( typeB == b3_capsuleShape )
		{
			radiusB = shapeB->capsule.radius;
		}
		else if ( typeB == b3_hullShape )
		{
			radiusB = 0.25f * shapeB->hull->innerRadius;
		}

		float maxRadius = b3MaxFloat( radiusA, radiusB );
		contact->rollingResistance = b3MaxFloat( materialA->rollingResistance, materialB->rollingResistance ) * maxRadius;
	}
	else
	{
		contact->rollingResistance = 0.0f;
	}

	b3Vec3 tangentVelocityA = b3RotateVector( xfA->q, materialA->tangentVelocity );
	b3Vec3 tangentVelocityB = b3RotateVector( xfB->q, materialB->tangentVelocity );
	contact->tangentVelocity = b3Sub( tangentVelocityA, tangentVelocityB );

	if ( world->preSolveFcn && ( contact->flags & b3_simEnablePreSolveEvents ) != 0 )
	{
		b3ShapeId shapeIdA = { shapeA->id + 1, world->worldId, shapeA->generation };
		b3ShapeId shapeIdB = { shapeB->id + 1, world->worldId, shapeB->generation };

		// this call assumes thread safety
		const b3Manifold* manifold = contact->manifolds;
		b3Pos point = b3OffsetPos( xfA->p, manifold->points[0].anchorA );
		b3Vec3 normal = manifold->normal;
		touching = world->preSolveFcn( shapeIdA, shapeIdB, point, normal, world->preSolveContext );
		if ( touching == false )
		{
			// disable contact
			b3ResizeContactManifolds( world, contact, 0 );

			// Invalidate recycling cache.
			contact->flags &= ~b3_relativeTransformValid;
			return false;
		}
	}

	if ( ( shapeA->flags & b3_enableHitEvents ) || ( shapeB->flags & b3_enableHitEvents ) )
	{
		contact->flags |= b3_simEnableHitEvent;
	}
	else
	{
		contact->flags &= ~b3_simEnableHitEvent;
	}

	return true;
}

// Update the contact manifold and touching status.
// Note: do not assume the shape AABBs are overlapping or are valid.
// The transforms and the arena are passed by pointer through the narrow phase. Passing these 24-28 byte structs by
// value puts them on the stack and the compiler's piecewise copy caused store forwarding stalls. Pass the
// caller's pointers down rather than pointers to recently written locals.
bool b3UpdateContact( b3World* world, int workerIndex, b3Contact* contact, b3Shape* shapeA, b3Vec3 localCenterA,
					  const b3WorldTransform* transformA, b3Shape* shapeB, b3Vec3 localCenterB,
					  const b3WorldTransform* transformB, bool isFast, const b3Arena* arena )
{
	b3WorldTransform xfA = *transformA;
	b3WorldTransform xfB = *transformB;

	bool touching;

	B3_ASSERT( shapeB->type != b3_compoundShape );

	if ( shapeA->type == b3_compoundShape )
	{
		int childIndex = contact->childIndex;
		b3ChildShape child = b3GetCompoundChild( shapeA->compound, childIndex );

		// Temporary child shape to match existing function signatures
		b3Shape childShapeA;
		memcpy( &childShapeA, shapeA, sizeof( b3Shape ) );

		childShapeA.type = child.type;

		// Handle child material for non-meshes.
		if ( child.type != b3_meshShape )
		{
			B3_ASSERT( 0 <= child.materialIndices[0] && child.materialIndices[0] < shapeA->materialCount );
			const b3SurfaceMaterial* parentMaterials = b3GetShapeMaterials( shapeA );
			childShapeA.material = parentMaterials[child.materialIndices[0]];
			childShapeA.materials = NULL;
			childShapeA.materialCount = 1;
		}

		if ( child.type == b3_capsuleShape )
		{
			childShapeA.capsule = child.capsule;
			if ( shapeB->type == b3_hullShape )
			{
				// Flip
				bool flip = true;
				touching = b3UpdateConvexContact( world, workerIndex, contact, shapeB, transformB, &childShapeA, transformA, flip, arena );
			}
			else
			{
				bool flip = false;
				touching = b3UpdateConvexContact( world, workerIndex, contact, &childShapeA, transformA, shapeB, transformB, flip, arena );
			}
		}
		else if ( child.type == b3_hullShape )
		{
			childShapeA.hull = child.hull;
			b3WorldTransform xfChild = b3MulWorldTransforms( xfA, child.transform );
			bool flip = false;
			touching = b3UpdateConvexContact( world, workerIndex, contact, &childShapeA, &xfChild, shapeB, transformB, flip, arena );
		}
		else if ( child.type == b3_meshShape )
		{
			childShapeA.mesh = child.mesh;
			b3WorldTransform xfChild = b3MulWorldTransforms( xfA, child.transform );

			touching = b3ComputeMeshManifolds( world, workerIndex, contact, &childShapeA, child.materialIndices, &xfChild, shapeB,
											   transformB, isFast, arena );

			if ( touching && ( ( shapeA->flags & b3_enableHitEvents ) || ( shapeB->flags & b3_enableHitEvents ) ) )
			{
				contact->flags |= b3_simEnableHitEvent;
			}
			else
			{
				contact->flags &= ~b3_simEnableHitEvent;
			}

			B3_ASSERT( ( touching == true && contact->manifoldCount > 0 ) ||
					   ( touching == false && contact->manifoldCount == 0 ) );
		}
		else
		{
			B3_ASSERT( child.type == b3_sphereShape );

			childShapeA.sphere = child.sphere;
			if ( shapeB->type == b3_capsuleShape || shapeB->type == b3_hullShape )
			{
				// Flip
				bool flip = true;
				touching = b3UpdateConvexContact( world, workerIndex, contact, shapeB, transformB, &childShapeA, transformA, flip, arena );
			}
			else
			{
				bool flip = false;
				touching = b3UpdateConvexContact( world, workerIndex, contact, &childShapeA, transformA, shapeB, transformB, flip, arena );
			}
		}

		// The anchor is relative to the child origin but oriented in world space.
		// Offset the anchor to be relative to the compound origin.
		int manifoldCount = contact->manifoldCount;
		b3Manifold* manifolds = contact->manifolds;
		b3Vec3 offset = b3RotateVector( xfA.q, child.transform.p );
		for ( int i = 0; i < manifoldCount; ++i )
		{
			b3Manifold* manifold = manifolds + i;
			int pointCount = manifold->pointCount;
			for ( int j = 0; j < pointCount; ++j )
			{
				b3ManifoldPoint* mp = manifold->points + j;
				mp->anchorA = b3Add( mp->anchorA, offset );
			}
		}
	}
	else if ( shapeA->type == b3_meshShape || shapeA->type == b3_heightShape )
	{
		// Does this contact touch a mesh or height-field?

		// Compute mesh manifolds
		touching = b3ComputeMeshManifolds( world, workerIndex, contact, shapeA, NULL, transformA, shapeB, transformB, isFast, arena );

		if ( touching && ( ( shapeA->flags & b3_enableHitEvents ) || ( shapeB->flags & b3_enableHitEvents ) ) )
		{
			contact->flags |= b3_simEnableHitEvent;
		}
		else
		{
			contact->flags &= ~b3_simEnableHitEvent;
		}

		B3_ASSERT( ( touching == true && contact->manifoldCount > 0 ) || ( touching == false && contact->manifoldCount == 0 ) );
	}
	else
	{
		// Convex-vs-convex
		bool flip = false;
		touching = b3UpdateConvexContact( world, workerIndex, contact, shapeA, transformA, shapeB, transformB, flip, arena );
	}

	if ( touching )
	{
		b3Vec3 centerA = b3RotateVector( xfA.q, localCenterA );
		b3Vec3 centerB = b3RotateVector( xfB.q, localCenterB );

		// Adjust anchors to be relative to center of mass
		b3Manifold* manifolds = contact->manifolds;
		for ( int i = 0; i < contact->manifoldCount; ++i )
		{
			b3Manifold* manifold = manifolds + i;
			for ( int j = 0; j < manifold->pointCount; ++j )
			{
				b3ManifoldPoint* mp = manifold->points + j;
				mp->anchorA = b3Sub( mp->anchorA, centerA );
				mp->anchorB = b3Sub( mp->anchorB, centerB );
			}
		}

		contact->flags |= b3_simTouchingFlag;
	}
	else
	{
		contact->flags &= ~b3_simTouchingFlag;
	}

	return touching;
}
