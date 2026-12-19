<?php
/**
 * @file
 * Drush hooks for hosting_static.
 *
 * Only the pre-task hook lives here: drush_HOOK_pre_hosting_task is found in
 * *.drush.inc files alone, and fires for every hosting-task run, hence the
 * task-type gate. The post-task hooks are module hooks and stay in the module.
 *
 * Everything the dialogs checked is checked again here, when the task runs:
 * the sites may have changed since, and a task can be queued without a
 * dialog. Only this hook tells the backend that the right to delete the site
 * was checked.
 *
 * PHP 5.6 floor: this file is loaded under the Drush-8 backend on every box
 * that carries the hosting tree.
 */

/**
 * Implements drush_hook_pre_hosting_task().
 */
function drush_hosting_static_pre_hosting_task($task) {
  // The commandfile is found by path, not by module state: without the module
  // its functions are not there, and this hook runs for every task.
  if (!module_exists('hosting_static')) {
    return;
  }
  $task = &drush_get_context('HOSTING_TASK');
  if (!isset($task->ref) || !isset($task->ref->type) || $task->ref->type != 'site') {
    return;
  }
  switch ($task->task_type) {
    case 'static_copy':
      _hosting_static_pre_copy_task($task);
      return;

    case 'static_cutover':
      _hosting_static_pre_cutover_task($task);
      return;

    case 'static_rename':
      _hosting_static_pre_rename_task($task);
      return;
  }
}

/**
 * The accounts behind a task: its author, and who queued it again.
 *
 * A retried task keeps its author and names the account that retried it. An
 * account that is gone reads FALSE, which no check passes.
 */
function _hosting_static_task_accounts($task) {
  $accounts = array(isset($task->uid) ? user_load($task->uid) : FALSE);
  if (!empty($task->queued_by)) {
    $accounts[] = user_load_by_name($task->queued_by);
  }
  return $accounts;
}

/**
 * Populate the backend invocation for the static_copy task.
 *
 * The command runs on the site. Its arguments are the copy's name and the
 * platform of static copies, neither of them taken from the task when the
 * site has a copy already.
 */
function _hosting_static_pre_copy_task($task) {
  $site = $task->ref;
  foreach (_hosting_static_task_accounts($task) as $account) {
    if (!hosting_static_may_copy($site, $account)) {
      drush_set_error('HOSTING_STATIC_COPY_DENIED', dt('The account behind this task may not make a static copy of @site.', array('@site' => $site->title)));
      return;
    }
  }

  $why = hosting_static_source_why($site);
  if ($why === '') {
    $blocks = hosting_static_copy_blocks($site);
    $why = $blocks ? reset($blocks) : '';
  }
  $row = hosting_static_copy_of($site->nid);
  $name = isset($task->task_args['new_uri']) ? hosting_site_clean_domain($task->task_args['new_uri']) : '';
  if ($why === '') {
    $why = hosting_static_name_why($name, $site, $row);
  }
  if ($why !== '') {
    drush_set_error('HOSTING_STATIC_COPY_REFUSED', $why);
    return;
  }

  if ($row) {
    $copy = node_load($row->nid, NULL, TRUE);
    $platform_nid = $copy->platform;
    $server_nid = $copy->db_server;
  }
  else {
    if (hosting_task_refuse_taken_name($task, $name)) {
      return;
    }
    $platform_nid = hosting_static_platform_for_new();
    $servers = array_keys(hosting_grav_none_db_servers());
    $server_nid = $servers ? $servers[0] : 0;
  }
  if (!$platform_nid) {
    drush_set_error('HOSTING_STATIC_COPY_NO_PLATFORM', dt('This panel has no platform for static copies.'));
    return;
  }
  if (!$server_nid) {
    drush_set_error('HOSTING_STATIC_COPY_NO_SERVER', dt('This panel has no server without a database, which a static copy is attached to. Grav support makes one.'));
    return;
  }

  $task->args[2] = '@' . $name;
  $task->args[3] = hosting_context_name($platform_nid);
  $task->options['new_db_server'] = hosting_context_name($server_nid);
  $task->options['static_source_nid'] = $site->nid;
  if (!empty($task->task_args['static_fresh'])) {
    $task->options['static_fresh'] = 1;
  }
  // For the copy's node, made after the task.
  $task->static_platform_nid = $platform_nid;
  $task->static_db_server_nid = $server_nid;
}

/**
 * Populate the backend invocation for the static_cutover task.
 *
 * The task is on the site it replaces, and the command runs on the copy: the
 * run is pointed at the copy's context, on a clone of the node so that the
 * loaded site keeps its own.
 */
function _hosting_static_pre_cutover_task($task) {
  $pair = hosting_static_pair($task->ref);
  if ($pair['why'] !== '') {
    drush_set_error('HOSTING_STATIC_CUTOVER_REFUSED', $pair['why']);
    return;
  }
  foreach (_hosting_static_task_accounts($task) as $account) {
    $why = hosting_static_replace_denied($pair, $account);
    if ($why !== '') {
      drush_set_error('HOSTING_STATIC_CUTOVER_DENIED', $why);
      return;
    }
  }
  if (!hosting_static_name_confirmed(isset($task->task_args['confirm']) ? $task->task_args['confirm'] : '', $pair['target'])) {
    drush_set_error('HOSTING_STATIC_CUTOVER_REFUSED', dt('The name typed in the dialog is not @name.', array('@name' => $pair['target'])));
    return;
  }

  $task->args[2] = $pair['target'];
  $task->options['static_confirm'] = $pair['target'];
  $task->options['static_cutover_checked'] = 1;
  // Only points of the copy as it is now: a retried task has its old answers,
  // and one given for an earlier run of the copy says nothing about this one.
  $accept = array();
  if (!empty($task->task_args['run']) && (int) $task->task_args['run'] === (int) $pair['row']->run_task) {
    $accept = array_intersect(
      hosting_static_points(isset($task->task_args['accept']) ? $task->task_args['accept'] : ''),
      hosting_static_copy_failed($pair['row'])
    );
  }
  $task->options['static_accept'] = implode(',', $accept);
  if (is_object($pair['source'])) {
    $task->options['cutover_source'] = hosting_context_name($pair['source']->nid);
    $task->options['cutover_source_nid'] = $pair['source']->nid;
    // The Delete drops the key's row; its name is what the copy needs to find
    // the certificate again.
    $key = (!empty($pair['source']->ssl_enabled) && function_exists('hosting_ssl_get_key')) ? hosting_ssl_get_key($pair['source']->ssl_key) : '';
    hosting_static_copy_save($pair['copy']->nid, array('source_ssl_key' => is_string($key) ? $key : ''));
  }

  $task->static_copy_nid = $pair['copy']->nid;
  $task->ref = clone $task->ref;
  $task->ref->hosting_name = $pair['copy']->hosting_name;
}

/**
 * Populate the backend invocation for the static_rename task.
 *
 * Queued by the replacement alone, in the form "new_uri=<name>": the copy
 * takes the name of its site and no other.
 */
function _hosting_static_pre_rename_task($task) {
  $name = isset($task->task_args['new_uri']) ? hosting_site_get_domain($task->task_args['new_uri']) : '';
  $pair = hosting_static_pair($task->ref);
  $why = $pair['why'];
  if ($why === '' && (!is_object($pair['copy']) || $pair['copy']->nid != $task->ref->nid)) {
    $why = dt('@site is not a static copy.', array('@site' => $task->ref->title));
  }
  if ($why === '' && $name !== $pair['target']) {
    $why = dt('This static copy takes the name @name and no other.', array('@name' => $pair['target']));
  }
  if ($why !== '') {
    drush_set_error('HOSTING_STATIC_RENAME_REFUSED', $why);
    return;
  }
  if (hosting_task_refuse_taken_name($task, $name, $task->ref->nid)) {
    return;
  }
  $task->args[2] = '@' . $name;
}
