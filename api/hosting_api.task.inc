<?php
/**
 * @file
 * Starting, cancelling and repeating tasks of a site or a platform through the
 * interface.
 *
 * A task with a dialog goes through the panel's own confirm form, submitted as
 * the person, one without through the function its button calls. Who may start
 * what is for the panel's own checks. This file translates, and says what
 * became of it: a new task, one that waits already, or why there is none.
 */

module_load_include('inc', 'hosting_api', 'hosting_api.site');
module_load_include('inc', 'hosting_api', 'hosting_api.backup');
module_load_include('inc', 'hosting_api', 'hosting_api.client');

/**
 * The types of tasks the interface offers for a site or a platform, and the
 * fields of their dialogs.
 *
 * A type that is not here is not offered, also when the panel has it: what a
 * dialog asks goes to commands on the server. Each field, keyed by its name:
 * - the name of the form's control, as form_set_error() writes it.
 * - what it takes: text, number, yes (true or false), name (of a site to be,
 *   or one to take over), platform (a number, of one this person may put a
 *   site on), upgrade (a number, or "build"), lines (a list of texts), ticks (a
 *   list of the choices), backup (its number) or backups (a list of them).
 * - needed: it has to be sent, because the dialog shows a choice made already
 *   and goes on with it: to throw changes away, say.
 * - also: other names under which the form complains about it.
 * - label: what it is called where the form leaves that to the page.
 */
function hosting_api_task_types($kind = 'site') {
  $yes = function ($control) {
    return array('parameters][' . $control, 'yes', 'needed' => TRUE);
  };
  $git = array(
    'git-pull' => array('reset_hard' => $yes('reset_hard')),
    'git-checkout' => array(
      'git_ref' => array('parameters][git_ref', 'text'),
      'reset_hard' => $yes('reset_hard'),
      'branch' => $yes('branch'),
      'push' => $yes('push'),
    ),
    'git-tag' => array(
      'git_ref' => array('parameters][git_ref', 'text'),
      'push' => $yes('push'),
      'checkout' => $yes('checkout'),
    ),
    'git-commit' => array(
      // Left out, everything that was changed.
      'files' => array('parameters][files', 'lines'),
      'message' => array('parameters][message', 'text'),
      'push' => $yes('push'),
    ),
  );
  if ($kind === 'platform') {
    return array(
      'verify' => array(),
      'lock' => array(),
      'unlock' => array(),
      'dlock' => array(),
      'dunlock' => array(),
      'delete' => array(),
      'platform_successor' => array(
        'mode' => array('parameters][mode', 'text'),
        'version' => array('parameters][version', 'text'),
        'scope' => array('parameters][scope', 'text'),
        'level' => array('parameters][level', 'text'),
        'security' => array('parameters][security', 'yes'),
        'name' => array('parameters][name', 'text'),
      ),
      'leftover_import' => array('leftover' => array('parameters][leftover', 'text', 'needed' => TRUE)),
    ) + $git;
  }
  $name = array('parameters][new_uri', 'name', 'also' => array('title', 'new_uri'));
  $server = array('parameters][new_db_server', 'number');
  $move = array(
    'new_uri' => $name,
    // The dialog itself offers what the site can go to and no other.
    'target_platform' => array('parameters][target_platform', 'number', 'label' => 'Platform'),
    'new_db_server' => $server,
  );
  $copy = array(
    'new_uri' => $name,
    'target_platform' => array('parameters][target_platform', 'platform', 'needed' => TRUE),
    'new_db_server' => $server,
  );
  $rename = array('new_uri' => $name);
  $cutover = array('target_domain' => array('parameters][target_domain', 'name'));
  return array(
    'verify' => array(),
    'enable' => array(),
    'disable' => array(),
    'login-reset' => array(),
    'delete' => array('delete_backups' => array('delete_backups', 'yes')),
    'backup' => array(
      'description' => array('parameters][description', 'text'),
      'backup_mode' => array('parameters][backup_mode', 'text'),
    ),
    'restore' => array('backup' => array('parameters][bid', 'backup', 'also' => array('no_backups'))),
    'backup-delete' => array('backups' => array('parameters', 'backups', 'also' => array('no_backups'))),
    'leftover_purge' => array(),
    'migrate' => $move,
    'clone' => $move,
    'flush_cache' => array(),
    'rebuild_registry' => array(),
    'utf8mb4_convert' => array(),
    'updates_report' => array(),
    'migrate_source' => array('source' => array('parameters][source', 'number', 'needed' => TRUE, 'also' => array('source'))),
    'drupal_upgrade' => array(
      'target_platform' => array('parameters][target_platform', 'upgrade', 'needed' => TRUE, 'label' => 'Platform'),
      'build_mode' => array('parameters][build_mode', 'text'),
      'build_version' => array('parameters][build_version', 'text'),
      'build_scope' => array('parameters][build_scope', 'text'),
      'build_level' => array('parameters][build_level', 'text'),
      'build_security' => array('parameters][build_security', 'yes'),
      'build_name' => array('parameters][build_name', 'text'),
    ),
    'drupal_upgrade_return' => array(),
    'backdrop_upgrade' => $copy,
    'backdrop_d6_upgrade' => $copy,
    'backdrop_cutover' => $cutover,
    'grav_upgrade' => array(),
    // The copy stays on the database server of the site.
    'grav_copy_upgrade' => array_diff_key($copy, array('new_db_server' => TRUE)),
    'grav_rename' => $rename,
    'grav_cutover' => $cutover,
    'txp_upgrade' => $copy,
    'txp_rename' => $rename,
    'txp_cutover' => $cutover,
    'static_copy' => array('new_uri' => $name, 'static_fresh' => array('parameters][static_fresh', 'yes')),
    // The points of its check that are accepted.
    'static_cutover' => array('accept' => array('parameters][accept', 'ticks')),
  ) + $git;
}

/**
 * The site or platform whose tasks a call is about, as its address says.
 */
function hosting_api_task_about($request) {
  return hosting_api_node($request['args'][0], strpos($request['address'], 'platforms/') === 0 ? 'platform' : 'site');
}

/**
 * GET sites/<nid>/tasks/available, and the same for a platform: what this
 * person may start on it now.
 *
 * With a type in the query that one alone, with the fields and the texts of its
 * dialog: the panel builds a dialog when it is opened, and some look at every
 * platform. Without one, beside what is open, what this person could start here
 * but not at this moment, and why.
 */
function hosting_api_task_available($request) {
  $node = hosting_api_task_about($request);
  $about = array($node->type => hosting_api_reference($node->nid));
  $asked = isset($request['query']['type']) ? $request['query']['type'] : NULL;
  $known = hosting_available_tasks($node->type);
  $types = hosting_api_task_types($node->type);
  if ($asked !== NULL) {
    $types = array_intersect_key($types, array($asked => TRUE));
  }
  $ended = $asked === NULL ? hosting_api_task_last_ended($node->nid) : array();
  $tasks = array();
  $closed = array();
  foreach ($types as $type => $fields) {
    $why = hosting_api_task_closed($node, $type);
    if ($why === NULL || ($asked !== NULL && $why !== '')) {
      continue;
    }
    $task = array(
      'type' => $type,
      'title' => hosting_api_plain($known[$type]['title']),
      'description' => isset($known[$type]['description']) ? hosting_api_task_words($known[$type]['description']) : '',
      // Whether the panel asks before it starts it.
      'asks' => !empty($known[$type]['dialog']),
    );
    if ($asked === NULL) {
      $task['last'] = isset($ended[$type]) ? $ended[$type] : NULL;
      if ($why !== '') {
        $closed[] = $task + array('why' => $why);
        continue;
      }
    }
    else {
      $form = $task['asks'] ? hosting_api_task_look($node, $type) : array();
      $controls = hosting_api_task_controls($form);
      $task['fields'] = hosting_api_task_offer($fields, $controls);
      $task['notes'] = array_merge(hosting_api_task_opening($form, $known[$type]), hosting_api_task_notes($form, $controls));
    }
    $tasks[] = $task;
  }
  if ($asked !== NULL && !$tasks) {
    hosting_api_refuse('not_allowed', 'This task cannot be started now, or not by you.');
  }
  return $about + array('tasks' => $tasks) + ($asked === NULL ? array('closed' => $closed) : array());
}

/**
 * Why a task cannot be started on a site or platform at this moment.
 *
 * @return string|null
 *   '' when it can; NULL when it is not for this person, or not for this object
 *   whatever becomes of it: then nothing is said of it.
 */
function hosting_api_task_closed($node, $type) {
  $open = hosting_api_task_is_open($node, $type);
  // One at work stands in its place, whatever the panel answers meanwhile: an
  // Enable or a Go back that runs closes itself there.
  $waiting = $open || hosting_api_task_may($node, $type) ? hosting_task_outstanding($node->nid, $type) : FALSE;
  if ($waiting) {
    return hosting_api_task_waits($waiting);
  }
  if ($open) {
    if (hosting_api_task_is_on_backups_page($node, $type) && hosting_api_backup_task($node->nid)) {
      return 'A task for the backups of this site has not ended yet.';
    }
    return hosting_api_task_kept_by_sites($node, $type);
  }
  if (hosting_task_outstanding($node->nid, 'delete')) {
    // The panel closes everything then: all else is over unless that Delete,
    // which stands in its place, is cancelled.
    return NULL;
  }
  $busy = hosting_api_task_successor_busy($node, $type);
  if ($busy !== '') {
    return $busy;
  }
  // The panel's own rules, asked about the site as it would be enabled.
  $words = array(
    HOSTING_SITE_DISABLED => 'The site is disabled.',
    HOSTING_SITE_QUEUED => 'The site is not installed yet.',
  );
  if ($node->type !== 'site' || !isset($words[$node->site_status]) || ($type === 'disable' && $node->site_status == HOSTING_SITE_DISABLED)) {
    return NULL;
  }
  $enabled = clone $node;
  $enabled->site_status = HOSTING_SITE_ENABLED;
  // What an Upgrade could go to is kept by the site's number alone, so for
  // each of the two states it is asked anew.
  drupal_static_reset('hosting_tasks_extra_drupal_upgrade_targets');
  $open = hosting_api_task_is_open($enabled, $type);
  drupal_static_reset('hosting_tasks_extra_drupal_upgrade_targets');
  return $open ? $words[$node->site_status] : NULL;
}

/**
 * Why a platform is not deleted while sites are on it, or ''.
 *
 * The panel queues that Delete all the same, and it ends with an error.
 */
function hosting_api_task_kept_by_sites($node, $type) {
  if ($node->type !== 'platform' || $type !== 'delete') {
    return '';
  }
  $site = db_query_range('SELECT s.nid FROM {hosting_site} s INNER JOIN {node} n ON n.vid = s.vid WHERE s.platform = :nid AND s.status <> :deleted', 0, 1, array(':nid' => $node->nid, ':deleted' => HOSTING_SITE_DELETED))->fetchField();
  return $site ? 'There are sites on it. Move or delete them first.' : '';
}

/**
 * Whether somebody has the panel's permission for a type on this object, be
 * the task open at the moment or not.
 */
function hosting_api_task_may($node, $type) {
  $known = hosting_available_tasks($node->type);
  // Some types have one for sites and another one for platforms.
  $permission = _hosting_task_create_permission($type, $node->type);
  return isset($known[$type]) && empty($known[$type]['hidden'])
    && $permission !== NULL && user_access($permission)
    && node_access($node->type === 'platform' ? 'update' : 'view', $node)
    && ($type === 'verify' || !hosting_api_task_is_panels_own($node));
}

/**
 * Why an Upgrade that could only build its platform first is closed now, or ''.
 */
function hosting_api_task_successor_busy($node, $type) {
  if ($type !== 'drupal_upgrade' || !hosting_api_task_may($node, $type) || !function_exists('hosting_tasks_extra_platform_successor_busy') || $node->site_status != HOSTING_SITE_ENABLED) {
    return '';
  }
  $busy = hosting_tasks_extra_platform_successor_busy($node->platform);
  if (!$busy) {
    return '';
  }
  // All that hosting_tasks_extra_drupal_upgrade_build_open() asks beside it.
  $account = $GLOBALS['user'];
  $platform = node_load($node->platform);
  $found = hosting_tasks_extra_drupal_upgrade_targets($node, $account);
  if (!in_array($found['state'], array('ready', 'not_ready', 'none'), TRUE)
    || !hosting_tasks_extra_drupal_upgrade_build_access($account)
    || !hosting_tasks_extra_build_include()
    || !$platform || !in_array($platform->platform_status, array(HOSTING_PLATFORM_ENABLED, HOSTING_PLATFORM_LOCKED))
    || !node_access('update', $platform)
    || hosting_tasks_extra_platform_successor_built($platform) !== ''
    || hosting_tasks_extra_platform_successor_shell_denied($platform, $account)) {
    return '';
  }
  if ($busy === 'delete') {
    return 'The platform of this site is being deleted.';
  }
  return $busy === 'platform_successor' ? "This platform's successor is being built." : "Another site's upgrade is building this platform's successor.";
}

/**
 * What is said of a task that has not ended.
 */
function hosting_api_task_waits($nid) {
  return node_load($nid)->task_status == HOSTING_TASK_PROCESSING ? 'It is running now.' : 'It is waiting to run.';
}

/**
 * How the last task of each type ended on a site or platform, keyed by type.
 *
 * One that was cancelled before it ran is none. Its number and time are for who
 * may list tasks, as beside the site.
 */
function hosting_api_task_last_ended($nid) {
  $shown = user_access('access task logs');
  $last = array();
  $rows = db_query('SELECT t.nid, t.task_type, t.task_status, t.executed, t.delta FROM {hosting_task} t INNER JOIN (
    SELECT MAX(e.vid) AS vid FROM {hosting_task} e WHERE e.rid = :nid AND e.executed > 0 AND e.task_status IN (:ended) GROUP BY LEFT(e.task_type, 64)
    ) l ON l.vid = t.vid', array(':nid' => $nid, ':ended' => array(HOSTING_TASK_SUCCESS, HOSTING_TASK_WARNING, HOSTING_TASK_ERROR)));
  foreach ($rows as $row) {
    $last[$row->task_type] = array(
      'nid' => $shown ? (int) $row->nid : NULL,
      'status' => hosting_api_task_status($row->task_status),
      // One the queue gave up may have no length: then nobody knows when.
      'finished' => $shown && $row->delta !== NULL ? (int) $row->executed + (int) $row->delta : NULL,
    );
  }
  return $last;
}

/**
 * POST sites/<nid>/tasks, and the same for a platform: starts a task.
 *
 * It waits in the queue afterwards.
 */
function hosting_api_task_queue($request) {
  $node = hosting_api_task_about($request);
  $nid = $node->nid;
  $types = hosting_api_task_types($node->type);
  $known = hosting_available_tasks($node->type);
  $type = isset($request['body']['type']) ? $request['body']['type'] : NULL;
  if (!is_string($type) || !isset($types[$type]) || !isset($known[$type]) || !empty($known[$type]['hidden'])) {
    hosting_api_refuse('invalid', '', array('type' => 'The interface has no such task for a ' . $node->type . '.'));
  }
  if (!hosting_api_task_is_open($node, $type)) {
    hosting_api_refuse('not_allowed', 'This task cannot be started now, or not by you.');
  }
  $kept = hosting_api_task_kept_by_sites($node, $type);
  if ($kept !== '') {
    hosting_api_refuse('not_allowed', $kept);
  }
  $sent = hosting_api_task_sent(isset($request['body']['arguments']) ? $request['body']['arguments'] : array(), $types[$type]);
  hosting_api_task_check_confirm($node, $type, $sent, $request['body']);

  $waiting = hosting_task_outstanding($nid, $type);
  if ($waiting) {
    $task = node_load($waiting);
    if ($task->task_status == HOSTING_TASK_QUEUED && !$sent && empty($task->task_args)) {
      return hosting_api_task_done($nid, $task, 'already_queued');
    }
    hosting_api_task_refuse_waiting($task);
  }
  if (hosting_api_task_is_on_backups_page($node, $type)) {
    hosting_api_backup_check_no_task($node);
  }

  if (empty($known[$type]['dialog'])) {
    return hosting_api_task_done($nid, hosting_add_task($nid, $type));
  }
  return hosting_api_task_done($nid, hosting_api_task_submit($node, $type, $sent, $types[$type]));
}

/**
 * POST tasks/<nid>/cancel: takes a task out of the queue before it runs.
 */
function hosting_api_task_cancel($request) {
  $task = hosting_api_task_named($request['args'][0]);
  if (!hosting_task_cancel_allowed($task)) {
    hosting_api_refuse('not_allowed');
  }
  if ($task->task_status == HOSTING_TASK_QUEUED && hosting_task_cancel_waiting($task, t('Task was cancelled.'))) {
    return hosting_api_task_done($task->rid, $task, 'cancelled');
  }
  // It has begun meanwhile, or it ended before.
  $task = hosting_api_task_named($task->nid);
  $facts = array('task' => hosting_api_task_facts($task));
  if (hosting_api_task_is_finished($task->task_status)) {
    hosting_api_refuse('changed', 'The task has ended already.', array(), $facts);
  }
  hosting_api_refuse('task_running', 'The task is running already.', array(), $facts);
}

/**
 * POST tasks/<nid>/retry: the same task once more, as a new one.
 */
function hosting_api_task_retry($request) {
  $task = hosting_api_task_named($request['args'][0]);
  $object = node_load($task->rid);
  $types = hosting_api_task_types($object->type);
  // What is not started here and yet repeated: it asks nothing anew. The three
  // for backups and copies are for who administers tasks, as the panel says.
  $more = array(
    'site' => array('install', 'import', 'export_backup', 'remove_export_backup'),
    'platform' => array('git-pull', 'git-checkout', 'git-tag', 'git-commit', 'platform_successor', 'drupal_upgrade_all', 'leftover_import'),
  );
  if (!isset($types[$task->task_type]) && !in_array($task->task_type, $more[$object->type], TRUE)) {
    hosting_api_refuse('not_allowed', 'This task is not repeated here.');
  }
  if ($task->task_type !== 'verify' && hosting_api_task_is_panels_own($object)) {
    hosting_api_refuse('not_allowed', 'The panel\'s own site and platform take a Verify and nothing else.');
  }
  if (!empty($task->task_args['upgrade_run']) && empty($task->task_args['queued_alone'])) {
    // The queue would take it and end it at once.
    hosting_api_refuse('not_allowed', 'This was a step of an upgrade, and it runs only inside one.');
  }
  $why = hosting_task_retry_refusal($task);
  if ($why === 'waiting' || $why === 'running') {
    hosting_api_task_refuse_waiting($task);
  }
  if ($why === 'moving') {
    hosting_api_refuse('panel_moving');
  }
  if ($why !== '') {
    hosting_api_refuse('not_allowed', $why === 'access' ? '' : hosting_api_plain(hosting_task_retry_refusal_message($why)));
  }
  $fields = isset($types[$task->task_type]) ? $types[$task->task_type] : array();
  $target = isset($task->task_args['target_platform']) ? $task->task_args['target_platform'] : NULL;
  if ($target !== NULL && isset($fields['target_platform']) && $fields['target_platform'][1] !== 'upgrade') {
    $panels = hosting_panel_platforms();
    $open = $fields['target_platform'][1] === 'platform' ? hosting_site_platform_is_open(node_load($target), $GLOBALS['user']) : hosting_migrate_target_is_offered($object, $target);
    if (!$open || isset($panels[$target])) {
      hosting_api_refuse('not_allowed', 'The platform this task was for is not open to this site and to you now. Start a new one.');
    }
  }
  $kept = hosting_api_task_kept_by_sites($object, $task->task_type);
  if ($kept !== '') {
    hosting_api_refuse('not_allowed', $kept);
  }
  hosting_api_task_check_confirm($object, $task->task_type, $task->task_args, $request['body']);
  // One that was asked nothing is folded into the same one that waits, any other
  // is a task of its own, as on the task's page.
  $waiting = empty($task->task_args) ? hosting_task_queued_nid($task->rid, $task->task_type) : 0;
  $new = hosting_task_retry_queue($task);
  $folded = $waiting && is_object($new) && $new->nid == $waiting;
  return hosting_api_task_done($task->rid, $new, $folded ? 'already_queued' : 'queued');
}

/**
 * POST tasks/<nid>/update-status: takes the status of a task that hangs from
 * what it wrote, and frees the queue it holds.
 *
 * As the button on the page of a running task: whether it does hang is for the
 * person to know.
 */
function hosting_api_task_update_status($request) {
  $task = hosting_api_task_named($request['args'][0]);
  if (!hosting_task_update_status_access($task)) {
    hosting_api_refuse('not_allowed');
  }
  if ($task->task_status != HOSTING_TASK_PROCESSING) {
    hosting_api_refuse('changed', 'The task does not run any more, or not yet.', array(), array('task' => hosting_api_task_facts($task)));
  }
  $state = array('values' => array('task' => $task->vid, 'op' => t('Update status')), 'programmed_bypass_access_check' => FALSE);
  drupal_form_submit('hosting_task_update_status_form', $state, $task->vid);
  return hosting_api_task_done($task->rid, $task, 'updated');
}

/**
 * GET sites/<nid>/options/migrate: where the site can be moved or copied to.
 *
 * With what the panel found when it compared the site with each platform: how
 * many of its packages are newer there, missing or older there, or too old
 * there for its database. The last of these close the platform to it.
 */
function hosting_api_task_targets($request) {
  $site = hosting_api_node($request['args'][0], 'site');
  $open = array();
  foreach (array('migrate', 'clone') as $type) {
    $open[$type] = hosting_api_task_is_open($site, $type);
  }
  if (!array_filter($open)) {
    hosting_api_refuse('not_allowed');
  }
  // Left behind by an upgrade: a move back would put the new database under
  // the old code.
  $left = function_exists('hosting_tasks_extra_drupal_upgrade_left_platforms') ? hosting_tasks_extra_drupal_upgrade_left_platforms($site) : array();
  // The platform the panel runs on is no place for a site.
  $targets = array_diff_key(hosting_migrate_targets($site), hosting_panel_platforms());
  hosting_api_read_objects(array_keys($targets));
  $platforms = array();
  foreach ($targets as $nid => $target) {
    $found = $target['status'] + array('upgrade' => 0, 'missing' => 0, 'downgrade' => 0, 'error' => 0);
    $platform = hosting_api_object($nid);
    $platforms[] = array(
      // The number is offered to be chosen, whoever may see the platform.
      'nid' => (int) $nid,
      'name' => $platform['name'],
      'current' => $target['current'],
      'upgrades' => (int) $found['upgrade'],
      'warnings' => $found['missing'] + $found['downgrade'],
      'errors' => (int) $found['error'],
      'note' => empty($found['ambiguous']) ? NULL : hosting_api_plain(isset($found['ambiguous_why']) ? $found['ambiguous_why'] : ''),
      'may_migrate' => $open['migrate'] && $target['possible'] && !in_array($nid, $left),
      'may_clone' => $open['clone'] && $target['possible'],
    );
  }
  return array('platforms' => $platforms);
}

/**
 * POST sites/<nid>/login-link: the link the last Reset password left, once.
 *
 * The panel keeps it for a day and gives it to the first who asks, of those
 * who may queue that task. It is in this answer alone: neither the record of
 * the request nor any log has it, and the same request sent again gets none.
 */
function hosting_api_task_login_link($request) {
  $site = hosting_api_node($request['args'][0], 'site');
  if (!hosting_api_task_is_open($site, 'login-reset')) {
    hosting_api_refuse('not_allowed');
  }
  $task = hosting_task_outstanding($site->nid, 'login-reset');
  if ($task) {
    hosting_api_task_refuse_waiting(node_load($task));
  }
  $kept = hosting_api_task_login_kept($site);
  if (!$kept) {
    hosting_api_refuse('not_found', 'There is no login link. Reset the password first.');
  }
  hosting_site_login_store()->clear('hosting:site:' . $site->nid . ':login_link');
  $once = array('link' => hosting_api_text($kept['link']));
  if (!empty($kept['password'])) {
    // A Grav site makes a new password instead, and the link is its login page.
    $once['username'] = hosting_api_text($kept['username'] !== '' ? $kept['username'] : 'admin');
    $once['password'] = $kept['password'];
  }
  return array(
    'object' => $site->nid,
    'task' => 0,
    'data' => array('given' => TRUE),
    'once' => $once,
  );
}

/**
 * The login link the panel keeps for a site, or NULL when there is none.
 */
function hosting_api_task_login_kept($site) {
  $kept = hosting_site_login_store()->get('hosting:site:' . $site->nid . ':login_link');
  return is_object($kept) && !empty($kept->data['link']) && $kept->data['expire'] > REQUEST_TIME ? $kept->data : NULL;
}

/**
 * Whether this person may start a task of this type on the site or platform as
 * it is.
 *
 * What the panel asks for the button. Whether one waits already is another
 * question.
 */
function hosting_api_task_is_open($node, $type) {
  $known = hosting_available_tasks($node->type);
  if (!isset($known[$type]) || !empty($known[$type]['hidden'])) {
    return FALSE;
  }
  if ($type !== 'verify' && hosting_api_task_is_panels_own($node)) {
    return FALSE;
  }
  if (hosting_api_task_is_on_backups_page($node, $type)) {
    return module_exists('hosting_site_backup_manager') && user_access('create ' . $type . ' task') && node_access('view', $node)
      && !(function_exists('hosting_static_task_is_refused') && hosting_static_task_is_refused($node, $type))
      && !hosting_task_outstanding($node->nid, 'delete');
  }
  return hosting_task_type_access($node, $type);
}

/**
 * Whether this is the panel's own site, or the code it runs on.
 *
 * They take a Verify and nothing else here, whoever asks.
 */
function hosting_api_task_is_panels_own($node) {
  return $node->type === 'platform' ? hosting_api_is_panel_platform($node) : hosting_api_is_panel($node);
}

/**
 * Whether a disabled site has this type on its Backups page alone.
 *
 * The site's own page offers it for an enabled site. That page switches it off
 * while any task for the site's backups waits or runs.
 */
function hosting_api_task_is_on_backups_page($node, $type) {
  return $node->type === 'site' && $node->site_status == HOSTING_SITE_DISABLED && in_array($type, array('restore', 'backup-delete'));
}

/**
 * A task of a site or a platform, as it is now, that this person may see.
 */
function hosting_api_task_named($nid) {
  entity_get_controller('node')->resetCache(array($nid));
  $task = hosting_api_node($nid, 'task');
  $object = node_load($task->rid);
  if (!$object || !in_array($object->type, array('site', 'platform'), TRUE)) {
    hosting_api_refuse('not_allowed', 'Only the tasks of sites and platforms are changed here.');
  }
  return $task;
}

/**
 * Refuses a task that takes something away until its name was typed.
 *
 * A Delete and a purge take the object itself, a cutover the site that has the
 * domain it is for.
 *
 * @param array $args
 *   What the task is asked for with.
 * @param array $body
 *   What was sent, with "confirm" in it.
 */
function hosting_api_task_check_confirm($node, $type, $args, $body) {
  $cutover = (bool) preg_match('/_cutover$/D', $type);
  if (!$cutover && !in_array($type, array('delete', 'leftover_purge'), TRUE)) {
    hosting_api_check_names(array_intersect_key($body, array('confirm' => 1)), array());
    return;
  }
  if ($type === 'static_cutover') {
    // The copy knows the one name it can take.
    $pair = hosting_static_pair($node);
    $names = array($pair['target']);
  }
  elseif ($cutover) {
    // As it was sent, and as the panel reads it.
    $names = isset($args['target_domain']) ? array($args['target_domain'], hosting_site_get_domain($args['target_domain'])) : array();
  }
  else {
    $names = $node->type === 'site' ? array($node->title, hosting_site_canonical_url($node)) : array($node->title);
  }
  // A page shows two spaces as one, and nobody minds capitals.
  $plain = function ($name) {
    return drupal_strtolower(trim(preg_replace('/\s+/', ' ', $name)));
  };
  $names = array_filter($names, function ($name) use ($plain) {
    return $plain($name) !== '';
  });
  if (!$names) {
    // The dialog says itself that the domain is missing.
    return;
  }
  $typed = isset($body['confirm']) && is_string($body['confirm']) ? $plain($body['confirm']) : '';
  if (!in_array($typed, array_map($plain, $names), TRUE)) {
    hosting_api_refuse('invalid', '', array('confirm' => 'Type the name of what goes, to confirm: ' . hosting_api_text(reset($names))));
  }
}

/**
 * Refuses because a task of the type has not ended yet, and says which.
 */
function hosting_api_task_refuse_waiting($task) {
  $running = $task->task_status == HOSTING_TASK_PROCESSING;
  hosting_api_refuse($running ? 'task_running' : 'already_waiting', $running ? 'Such a task is running now.' : '', array(), array(
    'task' => hosting_api_task_shown($task),
  ));
}

/**
 * What was sent for a dialog, checked for its kind alone.
 */
function hosting_api_task_sent($sent, $fields) {
  if (!is_array($sent) || ($sent && array_values($sent) === $sent)) {
    hosting_api_refuse('invalid', '', array('arguments' => 'This has to be an object.'));
  }
  $unknown = array();
  foreach (array_diff_key($sent, $fields) as $name => $value) {
    $unknown['arguments.' . $name] = 1;
  }
  hosting_api_check_names($unknown, array());
  $wrong = array();
  foreach ($sent as $name => $value) {
    switch ($fields[$name][1]) {
      case 'number':
      case 'platform':
      case 'backup':
        $right = is_int($value) && $value >= 0;
        $say = 'This has to be a number.';
        break;

      case 'yes':
        $right = is_bool($value);
        $say = 'This has to be true or false.';
        break;

      case 'upgrade':
        $right = $value === 'build' || (is_int($value) && $value >= 0);
        $say = 'This has to be a number, or the word build.';
        break;

      case 'lines':
        $right = is_array($value) && array_values($value) === $value && array_filter($value, 'is_string') === $value && !preg_grep('/[\r\n]|^\s*$/', $value);
        $say = 'This has to be a list of texts of one line each.';
        break;

      case 'ticks':
        $right = is_array($value) && array_values($value) === $value && array_filter($value, 'is_string') === $value;
        $say = 'This has to be a list of texts.';
        break;

      case 'backups':
        $right = is_array($value) && array_values($value) === $value && array_filter($value, 'is_int') === $value;
        $say = 'This has to be a list of numbers.';
        break;

      default:
        $right = is_string($value);
        $say = 'This has to be a text.';
    }
    if (!$right) {
      $wrong['arguments.' . $name] = $say;
    }
  }
  foreach ($fields as $name => $field) {
    if (!empty($field['needed']) && !array_key_exists($name, $sent)) {
      $wrong['arguments.' . $name] = 'This field is needed.';
    }
    if (strpos($name, 'build_') === 0 && isset($sent[$name]) && isset($sent['target_platform']) && $sent['target_platform'] !== 'build') {
      $wrong['arguments.' . $name] = 'This does nothing unless a new platform is built.';
    }
  }
  if ($wrong) {
    hosting_api_refuse('invalid', '', $wrong);
  }
  return $sent;
}

/**
 * What was sent, as the dialog's own submit would send it.
 */
function hosting_api_task_values($sent, $fields) {
  $values = array();
  foreach ($sent as $name => $value) {
    list($control, $kind) = $fields[$name];
    if ($kind === 'backups') {
      foreach ($value as $bid) {
        $values[$control][$bid] = '1';
      }
      continue;
    }
    if ($kind === 'yes') {
      // Any text ticks a box, "0" as well.
      $value = $value ? '1' : NULL;
    }
    elseif ($kind === 'lines') {
      $value = implode("\n", $value);
    }
    elseif ($kind === 'ticks') {
      $value = drupal_map_assoc($value);
    }
    drupal_array_set_nested_value($values, explode('][', $control), is_int($value) ? (string) $value : $value);
  }
  return $values;
}

/**
 * Submits a task's dialog as this person, or refuses with what it says.
 *
 * @return object|false
 *   The task in the queue, or FALSE when the panel queued none.
 */
function hosting_api_task_submit($node, $type, $sent, $fields) {
  $to = isset($sent['target_platform']) && $sent['target_platform'] !== 'build' ? $sent['target_platform'] : 0;
  $panels = hosting_panel_platforms();
  if (isset($panels[$to])) {
    hosting_api_refuse('invalid', '', array('arguments.target_platform' => 'This site cannot go to the platform you have chosen. Please choose one from the list.'));
  }
  $known = hosting_available_tasks($node->type);
  $values = hosting_api_task_values($sent, $fields);
  if ($type === 'static_cutover') {
    // It was typed, as for every other cutover; this dialog has a field for it.
    $pair = hosting_static_pair($node);
    $values['parameters']['confirm'] = $pair['target'];
  }
  $state = array(
    'values' => $values + array('op' => $known[$type]['title']),
    'programmed_bypass_access_check' => FALSE,
  );
  drupal_form_submit('hosting_task_confirm_form', $state, clone $node, $type);

  // Drupal drops a value for a control that is not there or not open, without
  // a word. Judged by the very form that was submitted: whatever it did is
  // taken back when the call is refused.
  $controls = isset($state['complete form']) ? hosting_api_task_controls($state['complete form']) : array();
  $closed = array();
  foreach ($sent as $name => $value) {
    if ($fields[$name][1] === 'backups') {
      foreach ($value as $i => $bid) {
        if (!isset($controls[$fields[$name][0] . '][' . $bid])) {
          hosting_api_refuse('invalid', '', array('arguments.' . $name . '.' . $i => 'This is not a backup of the site.'));
        }
      }
    }
    elseif ($fields[$name][1] === 'backup' && !isset($controls[$fields[$name][0]]['#options'][$value])) {
      hosting_api_refuse('invalid', '', array('arguments.' . $name => 'This is not a backup of the site.'));
    }
    elseif (!isset($controls[$fields[$name][0]])) {
      $closed['arguments.' . $name] = 'You may not set this here.';
    }
  }
  if ($closed) {
    hosting_api_refuse('field_not_allowed', '', $closed);
  }
  if ($type === 'drupal_upgrade' || $type === 'platform_successor') {
    $prefix = $type === 'drupal_upgrade' ? 'build_' : '';
    hosting_api_task_check_build($sent, isset($state['values']['parameters'][$prefix . 'mode']) ? $state['values']['parameters'][$prefix . 'mode'] : '', $prefix);
  }

  $errors = form_get_errors();
  if ($errors) {
    hosting_api_task_refuse($errors, $fields);
  }
  if (!array_key_exists('hosting_task', $state)) {
    throw new Exception('The dialog of ' . $type . ' queued nothing and gave no reason.');
  }
  return $state['hosting_task'];
}

/**
 * Refuses what a build of a newer platform would not look at.
 *
 * The page shows these once the way of building that uses them is chosen.
 *
 * @param string $mode
 *   The way it builds: what was sent, or what the dialog has chosen.
 * @param string $prefix
 *   What stands before the names: "build_" in the dialog of an upgrade.
 */
function hosting_api_task_check_build($sent, $mode, $prefix = 'build_') {
  $idle = array();
  foreach (array('version' => 'version', 'scope' => 'lock', 'level' => 'lock', 'security' => 'lock') as $name => $way) {
    if (array_key_exists($prefix . $name, $sent) && $mode !== $way) {
      $idle['arguments.' . $prefix . $name] = 'This does nothing unless ' . $prefix . 'mode is ' . $way . '.';
    }
  }
  if ($idle) {
    hosting_api_refuse('invalid', '', $idle);
  }
}

/**
 * Refuses with what a dialog said, each under the field it is about.
 */
function hosting_api_task_refuse($errors, $fields) {
  $names = array();
  foreach ($fields as $name => $field) {
    foreach (array_merge(array($field[0]), isset($field['also']) ? $field['also'] : array()) as $control) {
      $names[$control] = $name;
    }
  }
  $illegal = hosting_api_plain(t('An illegal choice has been detected. Please contact the site administrator.'));
  $said = array();
  foreach ($errors as $control => $text) {
    $text = hosting_api_task_words($text);
    if ($text === $illegal) {
      $text = 'This is not one of the choices.';
    }
    // What is about no field is about the task: it cannot be started now.
    $name = isset($names[$control]) ? 'arguments.' . $names[$control] : 'type';
    $said += array($name => $text);
  }
  hosting_api_refuse('invalid', '', $said);
}

/**
 * Builds a task's dialog for this person. Nothing is sent.
 */
function hosting_api_task_look($node, $type) {
  $state = array('programmed' => TRUE, 'programmed_bypass_access_check' => FALSE, 'values' => array(), 'input' => array()) + form_state_defaults();
  $state['build_info']['args'] = array(clone $node, $type);
  $form = drupal_retrieve_form('hosting_task_confirm_form', $state);
  drupal_prepare_form('hosting_task_confirm_form', $form, $state);
  $form = form_builder('hosting_task_confirm_form', $form, $state);
  // A look at the form is no submit: nothing is left behind of it.
  form_clear_error();
  drupal_get_messages();
  return $form;
}

/**
 * The text a dialog opens with, when a module has put its own in the place of
 * the task's description.
 */
function hosting_api_task_opening($form, $known) {
  if (!isset($form['help'])) {
    return array();
  }
  $usual = isset($known['description']) ? array('#markup' => '<p>' . $known['description'] . '</p>') : array();
  $opening = hosting_api_task_notes(array('opening' => $form['help']), array());
  return $opening === hosting_api_task_notes(array('opening' => $usual), array()) ? array() : $opening;
}

/**
 * The plain texts of a dialog that stand between its fields, in their order.
 *
 * As the dialog opens, and without the first one, which is the description of
 * the task. A paragraph or an item of a list is a text of its own; steps that
 * name each other by number keep it. A choice the page shows and does not open,
 * as a platform that is not ready for an Upgrade, is a text too: what it is and
 * why, since the fields have the open choices alone.
 */
function hosting_api_task_notes($form, $controls) {
  $notes = array();
  foreach (element_children($form, TRUE) as $key) {
    $child = $form[$key];
    if ((isset($child['#access']) && !$child['#access']) || in_array($key, array('help', 'actions'), TRUE) || hosting_api_task_is_hidden($child, $controls)) {
      continue;
    }
    if (isset($child['#type'], $child['#title']) && $child['#type'] === 'radio' && !empty($child['#disabled'])) {
      $why = isset($child['#description']) ? hosting_api_task_words($child['#description']) : '';
      $notes[] = hosting_api_task_words($child['#title']) . ($why === '' ? '' : '. ' . $why);
    }
    if (isset($child['#markup'])) {
      $title = isset($child['#title']) ? hosting_api_task_words($child['#title']) . ': ' : '';
      $markup = preg_replace_callback('#<ol\b.*?</ol>#is', function ($list) {
        $number = 0;
        return preg_replace_callback('#<li\b[^>]*>#i', function ($item) use (&$number) {
          return $item[0] . ++$number . '. ';
        }, $list[0]);
      }, $child['#markup']);
      foreach (preg_split('#</?(?:p|div|br|ol|ul|li|h[1-6]|table|tr|td|th)\b[^>]*>#i', $markup) as $text) {
        $text = hosting_api_task_words($text);
        if ($text !== '') {
          $notes[] = $title . $text;
          $title = '';
        }
      }
    }
    $notes = array_merge($notes, hosting_api_task_notes($child, $controls));
  }
  return $notes;
}

/**
 * Whether the page hides a part of a dialog until something is chosen.
 */
function hosting_api_task_is_hidden($element, $controls) {
  $shown = isset($element['#states']['visible']) ? $element['#states']['visible'] : array();
  foreach ($shown as $selector => $wanted) {
    $name = array();
    if (is_array($wanted) && isset($wanted['value']) && preg_match('/^:input\[name="([^"]+)"\]$/D', $selector, $name)) {
      $control = rtrim(str_replace('[', '][', $name[1]), ']');
      if (!isset($controls[$control]['#value']) || (string) $controls[$control]['#value'] !== (string) $wanted['value']) {
        return TRUE;
      }
    }
  }
  return FALSE;
}

/**
 * The controls of a dialog that take a value from this person.
 *
 * Keyed by the name form_set_error() knows them by. Buttons that stand for one
 * choice together are one control, with the open ones as its options.
 */
function hosting_api_task_controls($form) {
  $controls = array();
  $open = array($form);
  while ($open) {
    $element = array_shift($open);
    foreach (element_children($element) as $key) {
      $child = $element[$key];
      if ((isset($child['#access']) && !$child['#access']) || !empty($child['#disabled'])) {
        continue;
      }
      $type = isset($child['#type']) ? $child['#type'] : '';
      if ($type === 'radio') {
        $name = implode('][', $child['#parents']);
        if (!isset($controls[$name])) {
          $controls[$name] = array('#type' => 'radios', '#options' => array(), '#value' => NULL);
        }
        if (!empty($child['#attributes']['disabled'])) {
          // Shown, and refused when it is chosen.
          continue;
        }
        $controls[$name]['#options'][$child['#return_value']] = $child['#title'];
        if (isset($child['#default_value']) && (string) $child['#default_value'] === (string) $child['#return_value']) {
          $controls[$name]['#value'] = $child['#return_value'];
        }
      }
      elseif (in_array($type, array('textfield', 'textarea', 'select', 'radios', 'checkbox', 'checkboxes'))) {
        $controls[implode('][', $child['#parents'])] = $child;
      }
      else {
        $open[] = $child;
      }
    }
  }
  return $controls;
}

/**
 * The fields of a dialog that are there for this person, in the panel's words.
 */
function hosting_api_task_offer($fields, $controls) {
  $offer = array();
  foreach ($fields as $name => $field) {
    list($control, $kind) = $field;
    if ($kind === 'backups') {
      $choices = array();
      foreach ($controls as $at => $box) {
        if ($box['#type'] === 'checkbox' && strpos($at, $control . '][') === 0) {
          $choices[] = array('value' => (int) substr($at, strlen($control) + 2), 'label' => hosting_api_plain($box['#title']));
        }
      }
      if ($choices) {
        $offer[] = array('name' => $name, 'kind' => 'numbers', 'label' => 'Backups', 'help' => '', 'required' => TRUE, 'value' => array(), 'choices' => $choices);
      }
      continue;
    }
    if (!isset($controls[$control])) {
      continue;
    }
    $found = $controls[$control];
    $say = function ($value) use ($kind) {
      if ($kind === 'yes') {
        return (bool) $value;
      }
      if ($kind === 'lines' || !strlen((string) $value)) {
        return $kind === 'lines' ? array() : NULL;
      }
      return in_array($kind, array('number', 'platform', 'upgrade', 'backup')) && ctype_digit((string) $value) ? (int) $value : hosting_api_text($value);
    };
    $kinds = array('name' => 'text', 'platform' => 'number', 'upgrade' => 'number', 'backup' => 'number');
    $facts = array(
      'name' => $name,
      'kind' => isset($kinds[$kind]) ? $kinds[$kind] : $kind,
      'label' => isset($found['#title']) ? hosting_api_task_words($found['#title']) : (isset($field['label']) ? $field['label'] : ''),
      'help' => isset($found['#description']) ? hosting_api_task_words($found['#description']) : '',
      'required' => !empty($found['#required']) || !empty($field['needed']),
      'value' => $kind === 'ticks' ? array() : $say($found['#value']),
    );
    if (isset($found['#options'])) {
      $facts['choices'] = array();
      // The platform the panel runs on is no place for a site, whatever the
      // panel's own form lists.
      $panels = $name === 'target_platform' ? hosting_panel_platforms() : array();
      foreach ($found['#options'] as $option => $label) {
        if (!isset($panels[$option])) {
          $facts['choices'][] = array('value' => $say($option), 'label' => hosting_api_task_words($label));
        }
      }
      if (is_int($facts['value']) && isset($panels[$facts['value']])) {
        $facts['value'] = NULL;
      }
    }
    $offer[] = $facts;
  }
  return $offer;
}

/**
 * A text of the panel on one line, without its markup.
 *
 * Where a folder of the server is named, the last part of it is left; of an
 * address the login in it is left out, as in the log of a task.
 */
function hosting_api_task_words($text) {
  $text = trim(preg_replace('/\s+/', ' ', hosting_api_plain($text)));
  $text = hosting_api_hide_in_addresses($text);
  return preg_replace('#(?<![\w.:/~-])/(?:data|home|opt|root|var)/(?:[^\s/]+/)*#', '.../', $text);
}

/**
 * The answer to a change of the queue: the task, and what became of it.
 *
 * @param object|false $task
 *   The task, or FALSE when the panel queued none.
 */
function hosting_api_task_done($nid, $task, $result = 'queued') {
  $said = array();
  foreach (drupal_get_messages() as $kind => $messages) {
    if ($kind !== 'status') {
      $said = array_merge($said, array_map('hosting_api_plain', $messages));
    }
  }
  if (!is_object($task) || empty($task->nid)) {
    // The panel began to move meanwhile, or its own words say why.
    hosting_api_check_takes_changes();
    hosting_api_refuse('not_allowed', implode(' ', $said));
  }
  entity_get_controller('node')->resetCache(array($task->nid));
  $task = node_load($task->nid);
  return array(
    'object' => $nid,
    'task' => $task->nid,
    'data' => array(
      'result' => $result,
      'task' => $result === 'already_queued' ? hosting_api_task_shown($task) : hosting_api_task_facts($task),
      'warnings' => $said,
    ),
  );
}
