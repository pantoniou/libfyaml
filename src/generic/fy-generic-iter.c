/*
 * fy-generic-iter.c - the generic iterator
 *
 * Copyright (c) 2026 Pantelis Antoniou <pantelis.antoniou@konsulko.com>
 *
 * SPDX-License-Identifier: MIT
 */
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <string.h>
#include <stdlib.h>
#include <stdalign.h>
#include <ctype.h>
#include <errno.h>
#include <math.h>

#include <stdio.h>

/* for container_of */
#include "fy-list.h"
#include "fy-utf8.h"

#include "fy-allocator.h"
#include "fy-thread.h"

#include "fy-generic.h"

#include "fy-docstate.h"
#include "fy-emit.h"
#include "fy-input.h"

/* (re)build the duplicate set for the current document's root */
static int
fygi_anchor_build(struct fy_generic_iterator *fygi, fy_generic root)
{
	fygi->anchor_counter = 0;
	return fy_generic_find_duplicates(&fygi->anchor_set, root);
}

int fy_generic_iterator_setup(struct fy_generic_iterator *fygi, const struct fy_generic_iterator_cfg *cfg)
{
	memset(fygi, 0, sizeof(*fygi));

	if (cfg)
		fygi->cfg = *cfg;

	if (cfg && !fy_generic_schema_is_valid(cfg->schema))
		return -1;

	fygi->state = FYGIS_WAITING_STREAM_START;
	fygi->schema = cfg ? cfg->schema : FYGS_AUTO;
	fygi->vds = fy_invalid;
	fygi->iterate_root = fy_invalid;
	fygi->idx = (size_t)-1;

	/* suppress recycling if we must */
	fygi->suppress_recycling_force = getenv("FY_VALGRIND") && !getenv("FY_VALGRIND_RECYCLING");
	fygi->suppress_recycling = fygi->suppress_recycling_force;

	fy_eventp_list_init(&fygi->recycled_eventp);
	fy_token_list_init(&fygi->recycled_token);

	if (!fygi->suppress_recycling) {
		fygi->recycled_eventp_list = &fygi->recycled_eventp;
		fygi->recycled_token_list = &fygi->recycled_token;
	} else {
		fygi->recycled_eventp_list = NULL;
		fygi->recycled_token_list = NULL;
	}

	/* start with the stack pointing to the in place data */
	fygi->stack_top = (unsigned int)-1;
	fygi->stack_alloc = sizeof(fygi->in_place) / sizeof(fygi->in_place[0]);
	fygi->stack = fygi->in_place;

	/* set generator state accordingly */
	fygi->generator_state = 0;

	/* without configuration, is the default */
	if (!cfg)
		return 0;

	/* set the generator flags accordingly */
	switch (fygi->cfg.flags & FYGICF_WANT_MASK) {
	case FYGICF_WANT_STREAM_DOCUMENT_BODY_EVENTS:
		fygi->generator_state |= FYGIGF_WANTS_STREAM | FYGIGF_WANTS_DOC | FYGIGF_ENDS_AFTER_DOC;
		break;
	case FYGICF_WANT_DOCUMENT_BODY_EVENTS:
		fygi->generator_state |= FYGIGF_WANTS_DOC | FYGIGF_ENDS_AFTER_DOC;
		fygi->state = FYGIS_WAITING_DOCUMENT_START;
		break;
	case FYGICF_WANT_BODY_EVENTS:
		fygi->generator_state |= FYGIGF_ENDS_AFTER_BODY;
		fygi->state = FYGIS_WAITING_BODY_START_OR_DOCUMENT_END;
	default:
		break;
	}

	if (fygi->cfg.flags & FYGICF_AUTO_ANCHOR) {
		if (fy_generic_idset_setup(&fygi->anchor_set) < 0)
			return -1;
		fygi->auto_anchor = true;
	}

	return 0;
}

void fy_generic_iterator_cleanup(struct fy_generic_iterator *fygi)
{
	struct fy_token *fyt;
	struct fy_eventp *fyep;

	fy_document_state_unref(fygi->fyds);
	fygi->fyds = NULL;

	/* free the stack if it's not the inplace one */
	if (fygi->stack != fygi->in_place)
		free(fygi->stack);
	fygi->stack_top = (unsigned int)-1;
	fygi->stack_alloc = sizeof(fygi->in_place) / sizeof(fygi->in_place[0]);
	fygi->stack = fygi->in_place;

	while ((fyt = fy_token_list_pop(&fygi->recycled_token)) != NULL)
		fy_token_free(fyt);

	while ((fyep = fy_eventp_list_pop(&fygi->recycled_eventp)) != NULL)
		fy_eventp_free(fyep);

	fygi->state = FYGIS_WAITING_STREAM_START;
	fygi->schema = FYGS_AUTO;
	fygi->vds = fy_invalid;
	fygi->iterate_root = fy_invalid;
	fygi->idx = 0;
	fygi->count = 0;

	fy_generic_idset_cleanup(&fygi->anchor_set);
	fygi->auto_anchor = false;
}

struct fy_generic_iterator *
fy_generic_iterator_create_cfg(const struct fy_generic_iterator_cfg *cfg)
{
	struct fy_generic_iterator *fygi = NULL;
	int rc;

	fygi = malloc(sizeof(*fygi));
	if (!fygi)
		goto err_out;

	rc = fy_generic_iterator_setup(fygi, cfg);
	if (rc)
		goto err_out;

	return fygi;

err_out:
	fy_generic_iterator_destroy(fygi);
	return NULL;
}

struct fy_generic_iterator *fy_generic_iterator_create(void)
{
	return fy_generic_iterator_create_cfg(NULL);
}

void fy_generic_iterator_destroy(struct fy_generic_iterator *fygi)
{
	if (!fygi)
		return;
	fy_generic_iterator_cleanup(fygi);
	free(fygi);
}

static struct fy_token *
fygi_create_token(struct fy_generic_iterator *fygi, fy_generic v,
		  enum fy_token_type type, enum fy_scalar_style style)
{
	if (!fygi)
		return NULL;

	return fy_document_state_generic_create_token(fygi->fyds, v, type, style);
}

struct FY_GENERIC_CONTAINER_ALIGNMENT fygi_fast_event_data {
	fy_generic_indirect gi;
	fy_generic v;
	const char *anchor;
	const char *tag;
	const char *top_comment;
	const char *right_comment;
	const char *bottom_comment;
	int style;
	char tag_buf_local[128];
	char *tag_buf_alloc;
};

static void
fygi_fast_event_get_data(struct fy_generic_iterator *fygi, struct fy_emitter *emit,
			 fy_generic v,
			 struct fygi_fast_event_data *gd)
{
	const char *tag;
	struct fy_document_state *fyds;
	size_t formatted_tag_size;

	memset(gd, 0, sizeof(*gd));
	gd->style = -1;
	gd->v = v;

	if (fy_generic_is_direct(v))
		return;

	fy_generic_indirect_get(v, &gd->gi);
	if (fy_generic_get_type(v) != FYGT_ALIAS && fy_generic_is_valid(gd->gi.value))
		gd->v = gd->gi.value;

	if (fygi->cfg.flags & FYGICF_STRIP_LABELS)
		gd->gi.anchor = fy_invalid;
	if (fygi->cfg.flags & FYGICF_STRIP_TAGS)
		gd->gi.tag = fy_invalid;
	if (fygi->cfg.flags & FYGICF_STRIP_COMMENTS) {
		gd->gi.top_comment = fy_invalid;
		gd->gi.right_comment = fy_invalid;
		gd->gi.bottom_comment = fy_invalid;
	}
	if (fygi->cfg.flags & FYGICF_STRIP_STYLE)
		gd->gi.style = fy_invalid;
	if (fygi->cfg.flags & FYGICF_STRIP_FAILSAFE_STR)
		gd->gi.failsafe_str = fy_invalid;

	gd->anchor = fy_castp(&gd->gi.anchor, (const char *)NULL);
	gd->style = fy_cast(gd->gi.style, -1);
	gd->top_comment = fy_castp(&gd->gi.top_comment, (const char *)NULL);
	gd->right_comment = fy_castp(&gd->gi.right_comment, (const char *)NULL);
	gd->bottom_comment = fy_castp(&gd->gi.bottom_comment, (const char *)NULL);

	tag = fy_castp(&gd->gi.tag, (const char *)NULL);
	if (tag) {
		fyds = fy_emitter_get_document_state(emit);
		formatted_tag_size = fy_document_state_format_tag(
				fyds, tag, FY_NT,
				gd->tag_buf_local, sizeof(gd->tag_buf_local));
		if (formatted_tag_size < sizeof(gd->tag_buf_local))
			gd->tag = gd->tag_buf_local;
		else {
			gd->tag_buf_alloc =
				fy_document_state_format_tag_alloc(
					fyds, tag, FY_NT, NULL);
			if (gd->tag_buf_alloc)
				gd->tag = gd->tag_buf_alloc;
		}
	}
}

static void
fygi_fast_event_cleanup_data(struct fygi_fast_event_data *gd)
{
	if (!gd)
		return;
	if (gd->tag_buf_alloc)
		free(gd->tag_buf_alloc);
}

static int
fygi_fast_event_attach_comments(struct fygi_fast_event_data *gd,
				struct fy_event *fye)
{
	struct fy_token *fyt;
	int rc;

	if (!fye)
		return -1;

	if (!gd->top_comment && !gd->right_comment && !gd->bottom_comment)
		return 0;

	fyt = fy_event_get_token(fye);
	if (!fyt)
		return -1;

	if (gd->top_comment) {
		rc = fy_token_set_comment(fyt, fycp_top, gd->top_comment, FY_NT);
		if (rc)
			return -1;
	}
	if (gd->right_comment) {
		rc = fy_token_set_comment(fyt, fycp_right, gd->right_comment, FY_NT);
		if (rc)
			return -1;
	}
	if (gd->bottom_comment) {
		rc = fy_token_set_comment(fyt, fycp_bottom, gd->bottom_comment, FY_NT);
		if (rc)
			return -1;
	}
	return 0;
}

static int
fygi_fast_event_attach_collection_end_comment(struct fy_generic_iterator *fygi,
					      struct fygi_fast_event_data *gd,
					      struct fy_event *fye, fy_generic v)
{
	struct fy_token *fyt;
	fy_generic vcomm;
	enum fy_token_type ttype;
	enum fy_node_style ns;
	enum fy_collection_style cs;
	bool created = false;
	int rc;

	/* attach the bottom comment as top comment of the end sequence */
	vcomm = fy_generic_get_comment(v, fycp_bottom);
	if (fy_generic_is_invalid(vcomm))
		return 0;

	fyt = fy_event_get_token(fye);
	if (!fyt) {
		/* no sequence/mapping end token, must create */
		ns = FYNS_ANY;
		if (gd->style >= 0 && gd->style < FYCS_MAX) {
			cs = (enum fy_collection_style)gd->style;
			if (cs == FYCS_FLOW)
				ns = FYNS_FLOW;
			else if (cs == FYCS_BLOCK)
				ns = FYNS_BLOCK;
		}
		if (ns == FYNS_FLOW)
			ttype = fye->type == FYET_MAPPING_END ?
						FYTT_FLOW_MAPPING_END :
						FYTT_FLOW_SEQUENCE_END;
		else
			ttype = FYTT_BLOCK_END;

		fyt = fy_token_create_rl(fygi->recycled_token_list, ttype, NULL);
		if (!fyt)
			return -1;
		created = true;
	}
	rc = fy_token_set_comment(fyt, fycp_top, fy_castp(&vcomm, (const char *)NULL), FY_NT);
	if (rc) {
		/* the event owns a token that it already had */
		if (created)
			fy_token_unref(fyt);
		return -1;
	}

	if (fye->type == FYET_MAPPING_END)
		fye->mapping_end.mapping_end = fyt;
	else
		fye->sequence_end.sequence_end = fyt;

	return 0;
}

static inline bool
fygi_schema_empty_is_null(enum fy_generic_schema schema)
{
	switch (schema) {
	case FYGS_AUTO:
	case FYGS_YAML1_2_CORE:
	case FYGS_YAML1_1:
	case FYGS_YAML1_1_PYYAML:
		return true;
	default:
		return false;
	}
}

static enum fy_generic_schema
fygi_get_document_schema(struct fy_generic_iterator *fygi, fy_generic vds)
{
	enum fy_generic_schema schema;
	const char *schema_txt;

	if (!fygi)
		return FYGS_AUTO;

	schema = fygi->cfg.schema;
	if (fy_generic_is_mapping(vds)) {
		schema_txt = fy_get(vds, "schema", (const char *)NULL);
		if (schema_txt) {
			schema = fy_generic_schema_from_text(schema_txt);
			if (!fy_generic_schema_is_valid(schema))
				schema = fygi->cfg.schema;
		}
	}

	return fy_generic_schema_is_valid(schema) ? schema : FYGS_AUTO;
}

static bool
fygi_fast_scalar_text(fy_generic v, enum fy_generic_schema schema,
		      const char **textp, size_t *szp,
		      char *buf, size_t buf_size, char **allocp)
{
	enum fy_generic_type type;
	fy_generic_sized_string szstr;
	fy_generic_decorated_int dint;
	double f;
	int len;
	bool bv;

	if (!textp || !szp || !buf || !buf_size || !allocp)
		return false;

	*allocp = NULL;
	type = fy_generic_get_type(v);

	switch (type) {
	case FYGT_NULL:
		*textp = schema == FYGS_PYTHON ? "None" : "null";
		*szp = 4;
		return true;

	case FYGT_BOOL:
		bv = fy_cast(v, (_Bool)false);
		if (schema == FYGS_PYTHON) {
			*textp = bv ? "True" : "False";
			*szp = bv ? 4 : 5;
		} else {
			*textp = bv ? "true" : "false";
			*szp = bv ? 4 : 5;
		}
		return true;

	case FYGT_INT:
		dint = fy_cast(v, fy_dint_empty);
		if (!(dint.flags & FYGDIF_UNSIGNED_RANGE_EXTEND))
			len = snprintf(buf, buf_size, "%lld", dint.sv);
		else
			len = snprintf(buf, buf_size, "%llu", dint.uv);
		break;

	case FYGT_FLOAT:
		f = fy_cast(v, (double)NAN);
		if (isfinite(f))
			len = snprintf(buf, buf_size, "%g", f);
		else if (isnan(f))
			len = snprintf(buf, buf_size, ".nan");
		else if (isinf(f) > 0)
			len = snprintf(buf, buf_size, ".inf");
		else
			len = snprintf(buf, buf_size, "-.inf");
		break;

	case FYGT_STRING:
		szstr = fy_cast(v, fy_szstr_empty);
		if (szstr.size < buf_size) {
			if (szstr.size)
				memcpy(buf, szstr.data, szstr.size);
			buf[szstr.size] = '\0';
			*textp = buf;
		} else {
			*allocp = malloc(szstr.size + 1);
			if (!*allocp)
				return false;
			memcpy(*allocp, szstr.data, szstr.size);
			(*allocp)[szstr.size] = '\0';
			*textp = *allocp;
		}
		*szp = szstr.size;
		return true;

	default:
		return false;
	}

	if (len < 0 || (size_t)len >= buf_size)
		return false;

	*textp = buf;
	*szp = (size_t)len;
	return true;
}

static struct fy_event *
fygi_emit_event_create(struct fy_generic_iterator *fygi, struct fy_emitter *emit,
		       fy_generic v, bool start,
		       const char *auto_anchor, bool is_alias)
{
	struct fygi_fast_event_data gd_local, *gd = &gd_local;
	struct fy_event *fye = NULL;
	enum fy_generic_type type;
	enum fy_scalar_style ss;
	enum fy_collection_style cs;
	enum fy_node_style ns;
	const char *text;
	char buf[32];
	char *text_alloc = NULL;
	size_t sz;

	if (!fygi || !emit)
		return NULL;

	/* auto-anchor: a repeated value emitted as an alias is a leaf */
	if (is_alias) {
		fye = fy_emit_event_create(emit, FYET_ALIAS, auto_anchor);
		if (!fye)
			fygi->state = FYGIS_ERROR;
		return fye;
	}

	type = fy_generic_get_type(v);

	if (fy_generic_type_is_collection(type) && !start) {
		fye = fy_emit_event_create(emit, type == FYGT_SEQUENCE ?
				FYET_SEQUENCE_END : FYET_MAPPING_END);
		if (!fye)
			return NULL;

		/* attach any comments, the style comes from the collection */
		fygi_fast_event_get_data(fygi, emit, v, gd);
		(void)fygi_fast_event_attach_collection_end_comment(fygi, gd, fye, v);
		fygi_fast_event_cleanup_data(gd);

		return fye;
	}

	fygi_fast_event_get_data(fygi, emit, v, gd);
	v = gd->v;
	type = fy_generic_get_type(v);

	/* auto-anchor: stamp the generated anchor on the first appearance */
	if (auto_anchor)
		gd->anchor = auto_anchor;

	switch (type) {
	case FYGT_NULL:
	case FYGT_BOOL:
	case FYGT_INT:
	case FYGT_FLOAT:
	case FYGT_STRING:
		ss = FYSS_ANY;
		if (gd->style >= 0 && gd->style < FYSS_MAX)
			ss = (enum fy_scalar_style)gd->style;
		if (type != FYGT_STRING)
			ss = FYSS_PLAIN;
		if (!fygi_fast_scalar_text(v, fygi->schema, &text, &sz,
					   buf, sizeof(buf), &text_alloc))
			break;
		if (type == FYGT_STRING && sz == 0 && ss == FYSS_ANY &&
		    fygi_schema_empty_is_null(fygi->schema))
			ss = FYSS_DOUBLE_QUOTED;
		/*
		 * a string that reads back as another type is quoted, even if
		 * plain was asked; JSON quotes all strings anyway
		 */
		if (type == FYGT_STRING && (ss == FYSS_ANY || ss == FYSS_PLAIN) &&
		    fy_generic_plain_string_changes_type(fygi->schema, text, sz))
			ss = FYSS_DOUBLE_QUOTED;
		fye = fy_emit_event_create(emit, FYET_SCALAR, ss,
				text, sz, gd->anchor, gd->tag);
		free(text_alloc);
		break;

	case FYGT_SEQUENCE:
	case FYGT_MAPPING:
		ns = FYNS_ANY;
		if (gd->style >= 0 && gd->style < FYCS_MAX) {
			cs = (enum fy_collection_style)gd->style;
			if (cs == FYCS_FLOW)
				ns = FYNS_FLOW;
			else if (cs == FYCS_BLOCK)
				ns = FYNS_BLOCK;
		}
		fye = fy_emit_event_create(emit, type == FYGT_SEQUENCE ?
				FYET_SEQUENCE_START : FYET_MAPPING_START,
				ns, gd->anchor, gd->tag);
		break;

	case FYGT_ALIAS:
		text = fy_generic_get_alias_alloca(v);
		if (text && *text)
			fye = fy_emit_event_create(emit, FYET_ALIAS, text);
		break;

	default:
		break;
	}

	(void)fygi_fast_event_attach_comments(gd, fye);
	fygi_fast_event_cleanup_data(gd);

	if (!fye)
		fygi->state = FYGIS_ERROR;

	return fye;
}

static struct fy_event *
fygi_event_create(struct fy_generic_iterator *fygi, fy_generic v, bool start,
		  const char *auto_anchor, bool is_alias)
{
	struct fy_eventp *fyep;
	struct fy_event *fye;
	struct fy_token *fyt = NULL;
	struct fy_token *tag = NULL;
	struct fy_token *anchor = NULL;
	fy_generic_indirect gi;
	enum fy_generic_type type;
	enum fy_collection_style cstyle;
	enum fy_scalar_style sstyle;
	enum fy_token_type ttype;
	bool has_style, has_comment;
	int rc;

	/*
	 * Auto-anchor is only ever driven through the emitter path
	 * (fygi_emit_event_create); the raw token path does not synthesize
	 * anchor/alias tokens from generated names.
	 */
	if (auto_anchor || is_alias) {
		fygi->state = FYGIS_ERROR;
		return NULL;
	}

	fyep = fy_generic_iterator_eventp_alloc(fygi);
	if (!fyep) {
		fygi->state = FYGIS_ERROR;
		return NULL;
	}
	fye = &fyep->e;

	type = fy_generic_get_type(v);

	fy_generic_indirect_get(v, &gi);

	if (fygi->cfg.flags & FYGICF_STRIP_LABELS)
		gi.anchor = fy_invalid;
	if (fygi->cfg.flags & FYGICF_STRIP_TAGS)
		gi.tag = fy_invalid;
	if (fygi->cfg.flags & FYGICF_STRIP_COMMENTS) {
		gi.top_comment = fy_invalid;
		gi.right_comment = fy_invalid;
		gi.bottom_comment = fy_invalid;
	}
	if (fygi->cfg.flags & FYGICF_STRIP_STYLE)
		gi.style = fy_invalid;
	if (fygi->cfg.flags & FYGICF_STRIP_FAILSAFE_STR)
		gi.failsafe_str = fy_invalid;

	has_style = fy_generic_is_int_type(gi.style);
	has_comment = fy_generic_is_string(gi.top_comment) ||
		      fy_generic_is_string(gi.right_comment) ||
		      fy_generic_is_string(gi.bottom_comment);

	cstyle = FYCS_ANY;
	sstyle = FYSS_ANY;
	if (has_style) {
		if (fy_generic_type_is_scalar(type))
			sstyle = fy_cast(gi.style, FYSS_ANY);
		else if (fy_generic_type_is_collection(type))
			cstyle = fy_cast(gi.style, FYCS_ANY);
	}

	if (fy_generic_is_string(gi.anchor)) {
		anchor = fygi_create_token(fygi, gi.anchor, FYTT_ANCHOR, FYSS_ANY);
		if (!anchor)
			goto err_out;
	}

	if (fy_generic_is_string(gi.tag)) {
		tag = fygi_create_token(fygi, gi.tag, FYTT_TAG, FYSS_ANY);
		if (!tag)
			goto err_out;
	}

	fyt = NULL;
	if (fy_generic_type_is_scalar(type) || type == FYGT_ALIAS) {
		fyt = fygi_create_token(fygi, v,
					type != FYGT_ALIAS ? FYTT_SCALAR : FYTT_ALIAS,
					sstyle);
		if (!fyt)
			goto err_out;

	} else if (fy_generic_type_is_collection(type) && (has_style || has_comment)) {

		ttype = type == FYGT_SEQUENCE ?
			(start ?
				(cstyle == FYCS_FLOW ? FYTT_FLOW_SEQUENCE_START : FYTT_BLOCK_SEQUENCE_START) :
				FYTT_FLOW_SEQUENCE_END) :
			(start ?
				(cstyle == FYCS_FLOW ? FYTT_FLOW_MAPPING_START : FYTT_BLOCK_MAPPING_START) :
				FYTT_FLOW_MAPPING_END);
		fyt = fy_token_create_rl(fygi->recycled_token_list, ttype, NULL, 0);
		if (!fyt)
			goto err_out;
	}

	if (has_comment && fyt) {
		if (fy_generic_is_string(gi.top_comment)) {
			rc = fy_token_set_comment(fyt, fycp_top, fy_castp(&gi.top_comment, ""), FY_NT);
			if (rc)
				goto err_out;
		}
		if (fy_generic_is_string(gi.right_comment)) {
			rc = fy_token_set_comment(fyt, fycp_right, fy_castp(&gi.right_comment, ""), FY_NT);
			if (rc)
				goto err_out;
		}
		if (fy_generic_is_string(gi.bottom_comment)) {
			rc = fy_token_set_comment(fyt, fycp_bottom, fy_castp(&gi.bottom_comment, ""), FY_NT);
			if (rc)
				goto err_out;
		}
	}

	switch (type) {

	case FYGT_NULL:
	case FYGT_BOOL:
	case FYGT_INT:
	case FYGT_FLOAT:
	case FYGT_STRING:
	case FYGT_ALIAS:

		if (type != FYGT_ALIAS) {
			fye->type = FYET_SCALAR;
			fye->scalar.anchor = anchor;
			fye->scalar.tag = tag;
			fye->scalar.value = fyt;
			anchor = tag = fyt = NULL;
		} else {
			fye->type = FYET_ALIAS;
			fye->alias.anchor = fyt;
		}
		fyt = NULL;
		break;


	case FYGT_SEQUENCE:
		if (start) {
			fye->type = FYET_SEQUENCE_START;
			fye->sequence_start.anchor = anchor;
			fye->sequence_start.tag = tag;
			fye->sequence_start.sequence_start = fyt;
			anchor = tag = NULL;
		} else {
			fye->type = FYET_SEQUENCE_END;
			fye->sequence_end.sequence_end = fyt;
		}
		fyt = NULL;
		break;

	case FYGT_MAPPING:
		if (start) {
			fye->type = FYET_MAPPING_START;
			fye->mapping_start.anchor = anchor;
			fye->mapping_start.tag = tag;
			fye->mapping_start.mapping_start = fyt;
			anchor = tag = NULL;
		} else {
			fye->type = FYET_MAPPING_END;
			fye->mapping_end.mapping_end = fyt;
		}
		fyt = NULL;
		break;

	default:
		goto err_out;
	}

	fy_token_unref(anchor);
	fy_token_unref(tag);
	return fye;

err_out:
	fy_token_unref(fyt);
	fy_token_unref(tag);
	fy_token_unref(anchor);
	/* the type of the event is still none, so it recycles clean */
	fy_generic_iterator_eventp_recycle(fygi, fyep);
	fygi->state = FYGIS_ERROR;
	return NULL;
}

struct fy_event *
fy_generic_iterator_stream_start(struct fy_generic_iterator *fygi)
{
	struct fy_event *fye;

	if (!fygi || fygi->state == FYGIS_ERROR)
		return NULL;

	/* both none and stream start are the same for this */
	if (fygi->state != FYGIS_WAITING_STREAM_START &&
	    fygi->state != FYGIS_WAITING_STREAM_END_OR_DOCUMENT_START)
		goto err_out;

	fye = fy_generic_iterator_event_create(fygi, FYET_STREAM_START);
	if (!fye)
		goto err_out;

	fygi->state = FYGIS_WAITING_DOCUMENT_START;
	return fye;

err_out:
	fygi->state = FYGIS_ERROR;
	return NULL;
}

struct fy_event *
fy_generic_iterator_stream_end(struct fy_generic_iterator *fygi)
{
	struct fy_event *fye;

	if (!fygi || fygi->state == FYGIS_ERROR)
		return NULL;

	if (fygi->state != FYGIS_WAITING_STREAM_END_OR_DOCUMENT_START &&
	    fygi->state != FYGIS_WAITING_DOCUMENT_START)
		goto err_out;

	fye = fy_generic_iterator_event_create(fygi, FYET_STREAM_END);
	if (!fye)
		goto err_out;

	fygi->state = FYGIS_WAITING_STREAM_START;
	return fye;

err_out:
	fygi->state = FYGIS_ERROR;
	return NULL;
}

struct fy_event *
fy_generic_iterator_document_start_internal(struct fy_generic_iterator *fygi)
{
	struct fy_event *fye = NULL;
	struct fy_eventp *fyep;

	if (!fygi || fygi->state == FYGIS_ERROR)
		return NULL;

	/* we can transition to document start only from document start or stream end */
	if (fygi->state != FYGIS_WAITING_DOCUMENT_START &&
	    fygi->state != FYGIS_WAITING_STREAM_END_OR_DOCUMENT_START)
		goto err_out;

	fyep = fy_generic_iterator_eventp_alloc(fygi);
	if (!fyep)
		goto err_out;

	fye = &fyep->e;

	/* suppress recycling if we must */
	fygi->suppress_recycling = fygi->suppress_recycling_force;

	if (!fygi->suppress_recycling) {
		fygi->recycled_eventp_list = &fygi->recycled_eventp;
		fygi->recycled_token_list = &fygi->recycled_token;
	} else {
		fygi->recycled_eventp_list = NULL;
		fygi->recycled_token_list = NULL;
	}

	fye->type = FYET_DOCUMENT_START;
	fye->document_start.document_start = NULL;
	fye->document_start.document_state = fy_document_state_ref(fygi->fyds);
	fye->document_start.implicit = fy_document_state_start_implicit(fygi->fyds);

	/* and go into body */
	fygi->state = FYGIS_WAITING_BODY_START_OR_DOCUMENT_END;

	/* auto-anchor: (re)build the duplicate set for this document */
	if (fygi->auto_anchor &&
	    fygi_anchor_build(fygi, fygi->iterate_root) < 0)
		goto err_out;

	return fye;

err_out:
	fy_generic_iterator_event_free(fygi, fye);
	fygi->state = FYGIS_ERROR;
	return NULL;
}

struct fy_event *
fy_generic_iterator_document_start(struct fy_generic_iterator *fygi, fy_generic vds)
{
	if (!fygi || fy_generic_dir_get_document_count(vds) <= 0)
		goto err_out;

	fygi->vds = vds;
	if (fy_generic_is_invalid(fygi->vds))
		goto err_out;
	fygi->schema = fygi_get_document_schema(fygi, fygi->vds);
	fygi->iterate_root = fy_generic_vds_get_root(fygi->vds);
	if (fy_generic_is_invalid(fygi->iterate_root))
		goto err_out;

	/* it's OK if it's NULL */
	fygi->fyds = fy_generic_vds_get_document_state(fygi->vds);
	if (!fygi->fyds)
		goto err_out;

	return fy_generic_iterator_document_start_internal(fygi);

err_out:
	return NULL;
}

struct fy_event *
fy_generic_iterator_document_end(struct fy_generic_iterator *fygi)
{
	struct fy_event *fye;

	if (!fygi || fygi->state == FYGIS_ERROR)
		return NULL;

	if (fy_generic_is_invalid(fygi->vds) || fygi->state != FYGIS_WAITING_DOCUMENT_END)
		goto err_out;

	fye = fy_generic_iterator_event_create(fygi, FYET_DOCUMENT_END,
			fy_document_state_end_implicit(fygi->fyds) ? 1 : 0);
	if (!fye)
		goto err_out;

	fy_document_state_unref(fygi->fyds);
	fygi->fyds = NULL;

	fygi->vds = fy_invalid;
	fygi->iterate_root = fy_invalid;

	fygi->state = FYGIS_WAITING_STREAM_END_OR_DOCUMENT_START;
	return fye;

err_out:
	fygi->state = FYGIS_ERROR;
	return NULL;
}

static bool
fy_generic_iterator_ensure_space(struct fy_generic_iterator *fygi, unsigned int space)
{
	struct fy_generic_iterator_body_state *new_stack;
	size_t new_size, copy_size;
	unsigned int new_stack_alloc;

	/* empty stack should always have enough space */
	if (fygi->stack_top == (unsigned int)-1) {
		assert(fygi->stack_alloc >= space);
		return true;
	}

	if (fygi->stack_top + space < fygi->stack_alloc)
		return true;

	/* make sure we have enough space */
	new_stack_alloc = fygi->stack_alloc * 2;
	while (fygi->stack_top + space >= new_stack_alloc)
		new_stack_alloc *= 2;

	new_size = new_stack_alloc * sizeof(*new_stack);

	if (fygi->stack == fygi->in_place) {
		new_stack = malloc(new_size);
		if (!new_stack)
			return false;
		copy_size = (fygi->stack_top + 1) * sizeof(*new_stack);
		memcpy(new_stack, fygi->stack, copy_size);
	} else {
		new_stack = realloc(fygi->stack, new_size);
		if (!new_stack)
			return false;
	}
	fygi->stack = new_stack;
	fygi->stack_alloc = new_stack_alloc;
	return true;
}

static bool
fygi_push_collection(struct fy_generic_iterator *fygi, fy_generic v)
{
	struct fy_generic_iterator_body_state *s;

	/* make sure there's enough space */
	if (!fy_generic_iterator_ensure_space(fygi, 1))
		return false;

	/* get the next */
	fygi->stack_top++;
	s = &fygi->stack[fygi->stack_top];
	s->v = v;
	s->idx = 0;
	s->processed_key = false;

	return true;
}

static inline void
fygi_pop_collection(struct fy_generic_iterator *fygi)
{
	assert(fygi->stack_top != (unsigned int)-1);
	fygi->stack_top--;
}

static inline struct fy_generic_iterator_body_state *
fygi_last_collection(struct fy_generic_iterator *fygi)
{
	if (fygi->stack_top == (unsigned int)-1)
		return NULL;
	return &fygi->stack[fygi->stack_top];
}

bool
fy_generic_iterator_body_next_internal(struct fy_generic_iterator *fygi,
					struct fy_generic_iterator_body_result *res)
{
	struct fy_generic_iterator_body_state *s;
	fy_generic v, vcol;
	bool end;
	const fy_generic_map_pair *pairs;
	const fy_generic *items;
	size_t count;
	uintmax_t id;
	int rc;

	if (!fygi || !res || fygi->state == FYGIS_ERROR)
		return false;

	if (fygi->state != FYGIS_WAITING_BODY_START_OR_DOCUMENT_END &&
	    fygi->state != FYGIS_BODY)
		goto err_out;

	end = false;
	s = fygi_last_collection(fygi);
	if (!s) {

		v = fygi->iterate_root;
		/* empty root, or last */
		if (fy_generic_is_invalid(v) || fygi->state == FYGIS_BODY) {
			fygi->state = FYGIS_WAITING_DOCUMENT_END;
			return false;
		}

		/* ok, in body proper */
		fygi->state = FYGIS_BODY;

	} else {

		vcol = s->v;
		assert(fy_generic_is_valid(vcol));

		v = fy_invalid;
		if (fy_generic_is_sequence(vcol)) {
			items = fy_generic_sequence_get_items(vcol, &count);
			if (s->idx < count)
				v = items[s->idx++];
			else
				v = fy_invalid;

		} if (fy_generic_is_mapping(vcol)) {
			pairs = fy_generic_mapping_get_pairs(vcol, &count);
			if (s->idx < count) {
				if (!s->processed_key) {
					v = pairs[s->idx].key;
					s->processed_key = true;
				} else {
					v = pairs[s->idx++].value;
					s->processed_key = false;
				}
			} else
				v = fy_invalid;
		}

		/* if no next node in the collection, it's the end of the collection */
		if (fy_generic_is_invalid(v)) {
			v = vcol;
			end = true;
		}
	}

	assert(fy_generic_is_valid(v));

	res->is_alias = false;
	res->anchor = NULL;

	/*
	 * auto-anchor: a value that occurs more than once is emitted with a
	 * generated anchor on its first appearance and as an alias afterwards.
	 * Aliases are leaves, so we must not descend into a duplicate collection
	 * on subsequent appearances.
	 */
	if (fygi->auto_anchor && !end && !fy_generic_is_in_place(v)) {

		rc = fy_generic_idset_anchor(&fygi->anchor_set, v.v,
						 &fygi->anchor_counter, &id);
		if (rc < 0)
			goto err_out;
		if (rc != 0)
			res->anchor = fy_generic_auto_anchor_name(
				fygi->anchor_name_buf,
				sizeof(fygi->anchor_name_buf), id);
		if (rc == 2) {
			/* later appearance: emit as an alias, do not descend */
			res->is_alias = true;
			res->v = v;
			res->end = false;
			return true;
		}
		/* rc == 1: first appearance, fall through with the anchor attached */
	}

	/* only for collections */
	if (fy_generic_is_collection(v) || fy_generic_is_sequence(v)) {
		if (!end) {
			/* push the new sequence */
			if (!fygi_push_collection(fygi, v))
				goto err_out;
		} else
			fygi_pop_collection(fygi);
	}

	res->v = v;
	res->end = end;
	return true;

err_out:
	fygi->state = FYGIS_ERROR;
	return false;
}

static struct fy_event *
fy_generic_iterator_body_next_internal_emit(struct fy_generic_iterator *fygi,
					    struct fy_emitter *emit)
{
	struct fy_generic_iterator_body_result res;

	if (!fygi)
		return NULL;

	if (!fy_generic_iterator_body_next_internal(fygi, &res))
		return NULL;

	if (emit)
		return fygi_emit_event_create(fygi, emit, res.v, !res.end,
					      res.anchor, res.is_alias);

	return fygi_event_create(fygi, res.v, !res.end, res.anchor, res.is_alias);
}

struct fy_event *fy_generic_iterator_body_next(struct fy_generic_iterator *fygi)
{
	return fy_generic_iterator_body_next_internal_emit(fygi, NULL);
}

void
fy_generic_iterator_generic_start(struct fy_generic_iterator *fygi, fy_generic v)
{
	/* do nothing on error */
	if (!fygi || fygi->state == FYGIS_ERROR)
		return;

	/* and go into body */
	fygi->state = FYGIS_WAITING_BODY_START_OR_DOCUMENT_END;
	fygi->iterate_root = v;
	fygi->vds = fy_invalid;
}

fy_generic fy_generic_iterator_generic_next(struct fy_generic_iterator *fygi)
{
	struct fy_generic_iterator_body_result res;

	if (!fygi)
		return fy_invalid;

	/* do not return ending nodes, are not interested in them */
	do {
		if (!fy_generic_iterator_body_next_internal(fygi, &res))
			return fy_invalid;

	} while (res.end);

	return res.v;
}

bool fy_generic_iterator_get_error(struct fy_generic_iterator *fygi)
{
	if (!fygi)
		return true;

	if (fygi->state != FYGIS_ERROR)
		return false;

	fy_generic_iterator_cleanup(fygi);

	return true;
}

struct fy_event *
fy_generic_iterator_generate_emit_next(struct fy_generic_iterator *fygi, struct fy_emitter *emit)
{
	struct fy_event *fye = NULL;
	int rc;

	if (!fygi || fygi->state == FYGIS_ERROR)
		return NULL;

	if (fygi->generator_state & FYGIGF_GENERATED_NULL)
		return NULL;

	/* wants stream events and not generated yet */
	if ((fygi->generator_state & (FYGIGF_WANTS_STREAM | FYGIGF_GENERATED_SS)) == FYGIGF_WANTS_STREAM) {

		rc = fy_generic_dir_get_document_count(fygi->cfg.vdir);
		/* 0 documents is valid... */
		fygi->count = rc >= 1 ? (size_t)rc : 0;
		fygi->idx = 0;
		fygi->vds = fy_invalid;
		fygi->iterate_root = fy_invalid;

		fye = fy_generic_iterator_stream_start(fygi);
		if (!fye)
			return NULL;
		fygi->generator_state |= FYGIGF_GENERATED_SS;
		return fye;
	}

	/* wants document events without stream events */
	if (!(fygi->generator_state & FYGIGF_WANTS_STREAM) &&
	    fygi->idx == (size_t)-1) {
		rc = fy_generic_dir_get_document_count(fygi->cfg.vdir);
		fygi->count = rc >= 1 ? (size_t)rc : 0;
		fygi->idx = 0;
		fygi->vds = fy_invalid;
		fygi->iterate_root = fy_invalid;
	}

	/* wants document events and not generated yet */
	if (fygi->idx < fygi->count &&
	   (fygi->generator_state & (FYGIGF_WANTS_DOC | FYGIGF_GENERATED_DS)) == FYGIGF_WANTS_DOC) {

		fygi->vds = fy_generic_dir_get_document_vds(fygi->cfg.vdir, fygi->idx);
		if (fy_generic_is_invalid(fygi->vds))
			goto err_out;
		fygi->schema = fygi_get_document_schema(fygi, fygi->vds);

		fygi->iterate_root = fy_generic_vds_get_root(fygi->vds);
		if (fy_generic_is_invalid(fygi->iterate_root))
			goto err_out;

		fygi->fyds = fy_generic_vds_get_document_state(fygi->vds);
		if (!fygi->fyds)
			goto err_out;

		fye = fy_generic_iterator_document_start_internal(fygi);
		if (!fye)
			return NULL;
		fygi->generator_state |= FYGIGF_GENERATED_DS;
		return fye;
	}

	/* generate body events... */
	if (fy_generic_is_valid(fygi->iterate_root) &&
	    !(fygi->generator_state & FYGIGF_GENERATED_BODY)) {
		fye = fy_generic_iterator_body_next_internal_emit(fygi, emit);
		if (fye)
			return fye;

		fygi->generator_state |= FYGIGF_GENERATED_BODY;
	}

	/* wants document events and not generated yet */
	if (fygi->idx < fygi->count &&
	    (fygi->generator_state & (FYGIGF_WANTS_DOC | FYGIGF_GENERATED_DE)) == FYGIGF_WANTS_DOC) {
		fye = fy_generic_iterator_document_end(fygi);
		if (!fye)
			return NULL;
		fygi->idx++;

		/* more? generate more */
		if (fygi->idx < fygi->count)
			fygi->generator_state &= ~(FYGIGF_GENERATED_DS | FYGIGF_GENERATED_BODY |
						   FYGIGF_GENERATED_DE);
		else
			fygi->generator_state |= FYGIGF_GENERATED_DE;	/* we're out */

		return fye;
	}

	/* wants stream events and not generated yet */
	if ((fygi->generator_state & (FYGIGF_WANTS_STREAM | FYGIGF_GENERATED_SE)) == FYGIGF_WANTS_STREAM) {
		fye = fy_generic_iterator_stream_end(fygi);
		if (!fye)
			return NULL;
		fygi->generator_state |= FYGIGF_GENERATED_SE;
		return fye;
	}

	fygi->generator_state |= FYGIGF_GENERATED_NULL;
	return NULL;

err_out:
	fygi->state = FYGIS_ERROR;
	return NULL;
}

struct fy_event *
fy_generic_iterator_generate_next(struct fy_generic_iterator *fygi)
{
	return fy_generic_iterator_generate_emit_next(fygi, NULL);
}
