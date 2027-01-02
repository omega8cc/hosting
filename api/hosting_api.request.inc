<?php
/**
 * @file
 * One call of the panel interface: who asks, what for, and the answer.
 *
 * An answer is {"ok": true, "data": {...}} or {"ok": false, "error": {"code":
 * "...", "message": "...", "fields": {...}}}. The code is one word of
 * hosting_api_codes(); the message is for a person and may change.
 */

/**
 * The most a caller may send, in bytes.
 */
define('HOSTING_API_BODY_LIMIT', 65536);

/**
 * A call that is refused. Thrown anywhere below hosting_api_answer_call().
 */
class HostingApiRefusal extends Exception {

  /**
   * One word of hosting_api_codes().
   *
   * @var string
   */
  public $word;

  /**
   * One message for each field that was wrong, keyed by its name.
   *
   * @var array
   */
  public $fields;

  /**
   * How the thing stands now, where that is why the call is refused.
   *
   * @var array
   */
  public $current;

  /**
   * Builds the refusal; without a message it says what the code always says.
   */
  public function __construct($word, $message = '', $fields = array(), $current = array()) {
    $codes = hosting_api_codes();
    $this->word = $word;
    $this->fields = $fields;
    $this->current = $current;
    parent::__construct($message === '' ? $codes[$word][1] : $message);
  }

}

/**
 * Every code an error can carry: its HTTP code and what it says.
 */
function hosting_api_codes() {
  return array(
    'bad_request' => array(400, 'The interface does not understand this request.'),
    'unknown_field' => array(400, 'The request holds a field this address does not take.'),
    'field_not_allowed' => array(400, 'The request holds a field you may not set.'),
    'request_key_missing' => array(400, 'A change needs a key of its own in X-Request-Key.'),
    'signed_out' => array(401, 'You are not signed in, or your sign-in has ended.'),
    'sign_in_failed' => array(401, 'The user name or the password is wrong.'),
    'second_factor_needed' => array(401, 'This account needs a code as the second step of its sign-in.'),
    'not_allowed' => array(403, 'You may not do this.'),
    'second_step_first' => array(403, 'This account has to set up two-factor sign-in first.'),
    'not_found' => array(404, 'There is nothing here, or nothing you may see.'),
    'changed' => array(409, 'This was changed in the meantime.'),
    'task_running' => array(409, 'A task is running on it.'),
    'already_waiting' => array(409, 'Such a task is waiting already.'),
    'still_running' => array(409, 'An earlier change is still being worked on. Send the same request again in a moment.'),
    'name_taken' => array(409, 'This name is taken.'),
    'request_key_reused' => array(409, 'This request key was used for another request.'),
    'invalid' => array(422, 'Some of the fields are not right.'),
    'too_many_attempts' => array(429, 'Too many failed attempts to sign in. Try again later.'),
    'too_many_writes' => array(429, 'Too many changes in a short time. Try again in a few minutes.'),
    'api_off' => array(503, 'The panel interface is not switched on.'),
    'panel_moving' => array(503, 'The control panel is moving to its new version. Try again in a few minutes.'),
    'maintenance' => array(503, 'The control panel is in maintenance mode.'),
    'standby' => array(503, 'This server is a standby copy, where nothing is changed.'),
    'failed' => array(500, 'Something went wrong.'),
  );
}

/**
 * The parts of the interface that are there, for "has" in GET status.
 *
 * A program asks for the word of a part and never for the version, so the parts
 * may come in any order.
 */
function hosting_api_parts() {
  return array(
    'overview',
    'find',
    'any_task',
    'bulk',
    'site_rest',
    'clients',
    'people',
    'second_step',
    'platforms',
    'packages',
    'whole_platform',
    'static_copies',
    'pass',
    'makes',
    'platforms_with_sites',
  );
}

/**
 * Every address of the interface.
 *
 * Keyed by method and path, where % is a number: of a node, behind "backups" of
 * a backup, or behind "people" of an account. Each names:
 * - file: the include file that holds the callback, hosting_api.<file>.inc.
 * - callback: gets the request and returns the data of the answer.
 * - query, body: the fields it takes. Any other is refused by its name.
 * - open: TRUE where the box key alone is enough.
 * - always: TRUE where it answers whatever the panel's state is.
 * - in maintenance: TRUE where it answers to everybody signed in while the
 *   panel is in maintenance mode.
 * - write: the type of node its path names, 'person' where it names an account,
 *   or 'account' where it names none. Such a call needs a request key and goes
 *   through hosting_api_write(), one at a time for each such thing.
 * - lock: a word all calls share that come one at a time whoever makes them, and
 *   the function that refuses who may not make one, asked before they wait.
 * - asks password: TRUE where the current password is among what is sent.
 * - second step: TRUE where it answers to who has to set up a second step of
 *   the sign-in before anything else.
 */
function hosting_api_routes() {
  // What a site has. Which of them a person may set is for the site form.
  $site = array(
    'title', 'client', 'profile', 'platform', 'language', 'db_server',
    'aliases', 'redirection', 'cron_interval', 'basic_auth', 'ssl', 'git',
    'civicrm',
  );
  // What a platform has: the fields of every way to build one.
  $platform = array(
    'name', 'path', 'web_server', 'built', 'makefile', 'makefile_working_copy',
    'managed_repository', 'managed_docroot', 'managed_reference', 'managed_pull', 'managed_close_old_webhook',
    'git_repository', 'git_reference', 'git_docroot',
    'composer_project', 'composer_version', 'composer_docroot',
    'composer_git_repository', 'composer_git_reference', 'composer_git_docroot',
  );
  return array(
    'GET status' => array('file' => 'read', 'callback' => 'hosting_api_read_status', 'open' => TRUE, 'always' => TRUE),
    'POST session' => array('file' => 'session', 'callback' => 'hosting_api_session_start', 'body' => array('name', 'password', 'address', 'code'), 'open' => TRUE),
    'POST session/pass' => array('file' => 'pass', 'callback' => 'hosting_api_pass_take', 'body' => array('pass', 'address'), 'open' => TRUE),
    'POST session/end' => array('file' => 'session', 'callback' => 'hosting_api_session_end', 'in maintenance' => TRUE, 'second step' => TRUE),
    'GET session' => array('file' => 'session', 'callback' => 'hosting_api_session_read'),
    'GET overview' => array('file' => 'list', 'callback' => 'hosting_api_overview'),
    'GET find' => array('file' => 'list', 'callback' => 'hosting_api_find', 'query' => array('name')),
    'GET sites' => array('file' => 'list', 'callback' => 'hosting_api_list_sites', 'query' => array('name', 'state', 'kind', 'client', 'platform', 'profile', 'order', 'after', 'rows')),
    'POST sites' => array('file' => 'site', 'callback' => 'hosting_api_site_create', 'body' => $site, 'write' => 'account'),
    'POST sites/tasks' => array('file' => 'bulk', 'callback' => 'hosting_api_bulk_sites', 'body' => array('type', 'sites', 'all', 'expect', 'confirm', 'next'), 'write' => 'account'),
    'GET sites/%' => array('file' => 'read', 'callback' => 'hosting_api_read_site', 'query' => array('with')),
    'POST sites/%' => array('file' => 'site', 'callback' => 'hosting_api_site_edit', 'body' => array_merge(array('revision'), $site), 'write' => 'site'),
    'GET sites/%/civicrm-key' => array('file' => 'facts', 'callback' => 'hosting_api_read_civicrm_key'),
    'GET sites/%/webhook' => array('file' => 'facts', 'callback' => 'hosting_api_read_webhook'),
    'POST sites/%/remove-record' => array('file' => 'facts', 'callback' => 'hosting_api_remove_record', 'body' => array('confirm'), 'write' => 'site'),
    'GET sites/%/backups' => array('file' => 'read', 'callback' => 'hosting_api_read_site_backups', 'query' => array('after', 'rows')),
    'POST sites/%/backups/%/export' => array('file' => 'backup', 'callback' => 'hosting_api_backup_export', 'write' => 'site'),
    'POST sites/%/backups/%/export/remove' => array('file' => 'backup', 'callback' => 'hosting_api_backup_export_remove', 'write' => 'site'),
    'GET sites/%/backups/%/file' => array('file' => 'backup', 'callback' => 'hosting_api_backup_read', 'query' => array('from')),
    'GET sites/%/backups/%/place' => array('file' => 'backup', 'callback' => 'hosting_api_backup_place'),
    'GET sites/%/tasks/available' => array('file' => 'task', 'callback' => 'hosting_api_task_available', 'query' => array('type')),
    'POST sites/%/tasks' => array('file' => 'task', 'callback' => 'hosting_api_task_queue', 'body' => array('type', 'arguments', 'confirm'), 'write' => 'site'),
    'GET sites/%/options/migrate' => array('file' => 'task', 'callback' => 'hosting_api_task_targets'),
    'POST sites/%/login-link' => array('file' => 'task', 'callback' => 'hosting_api_task_login_link', 'write' => 'site'),
    'GET options/site' => array('file' => 'site', 'callback' => 'hosting_api_site_options', 'query' => array('profile', 'platform')),
    'GET tasks' => array('file' => 'list', 'callback' => 'hosting_api_list_tasks', 'query' => array('state', 'type', 'since', 'by', 'site', 'object', 'order', 'after', 'rows')),
    'GET tasks/%' => array('file' => 'read', 'callback' => 'hosting_api_read_task'),
    'GET tasks/%/log' => array('file' => 'read', 'callback' => 'hosting_api_read_task_log', 'query' => array('after')),
    'POST tasks/%/cancel' => array('file' => 'task', 'callback' => 'hosting_api_task_cancel', 'write' => 'task'),
    'POST tasks/%/retry' => array('file' => 'task', 'callback' => 'hosting_api_task_retry', 'body' => array('confirm'), 'write' => 'task'),
    'POST tasks/%/update-status' => array('file' => 'task', 'callback' => 'hosting_api_task_update_status', 'write' => 'task'),
    'GET platforms/%/tasks/available' => array('file' => 'task', 'callback' => 'hosting_api_task_available', 'query' => array('type')),
    'POST platforms/%/tasks' => array('file' => 'task', 'callback' => 'hosting_api_task_queue', 'body' => array('type', 'arguments', 'confirm'), 'write' => 'platform'),
    'POST account/password' => array('file' => 'account', 'callback' => 'hosting_api_account_password', 'body' => array('current', 'password'), 'write' => 'account', 'asks password' => TRUE),
    'POST account/email' => array('file' => 'account', 'callback' => 'hosting_api_account_email', 'body' => array('current', 'mail'), 'write' => 'account', 'asks password' => TRUE),
    // Clients, and the platforms they may use.
    'GET clients' => array('file' => 'client', 'callback' => 'hosting_api_client_list', 'query' => array('name', 'after', 'rows')),
    'POST clients' => array('file' => 'client', 'callback' => 'hosting_api_client_create', 'body' => array('name', 'internal_name', 'mail'), 'write' => 'account', 'lock' => array('clients', 'hosting_api_client_check_may_create')),
    'GET clients/%' => array('file' => 'client', 'callback' => 'hosting_api_client_read'),
    'POST clients/%' => array('file' => 'client', 'callback' => 'hosting_api_client_edit', 'body' => array('revision', 'name', 'internal_name', 'add_person', 'remove_people'), 'write' => 'client'),
    'POST clients/%/delete' => array('file' => 'client', 'callback' => 'hosting_api_client_delete', 'body' => array('confirm'), 'write' => 'client'),
    'GET options/client' => array('file' => 'client', 'callback' => 'hosting_api_client_options'),
    'GET platforms/%/clients' => array('file' => 'client', 'callback' => 'hosting_api_client_platform_read'),
    'POST platforms/%/clients' => array('file' => 'client', 'callback' => 'hosting_api_client_platform_edit', 'body' => array('revision', 'add', 'remove'), 'write' => 'platform'),
    // Platforms. One field for each control of the panel's form.
    'GET platforms' => array('file' => 'platform', 'callback' => 'hosting_api_platform_list', 'query' => array('name', 'kind', 'state', 'sites', 'order', 'after', 'rows')),
    'POST platforms' => array('file' => 'platform', 'callback' => 'hosting_api_platform_create', 'body' => $platform, 'write' => 'account', 'lock' => array('platforms', 'hosting_api_platform_check_may_create')),
    'POST platforms/tasks' => array('file' => 'platform', 'callback' => 'hosting_api_platform_bulk', 'body' => array('type', 'platforms', 'all', 'expect', 'confirm', 'next'), 'write' => 'account'),
    'GET platforms/%' => array('file' => 'platform', 'callback' => 'hosting_api_platform_read', 'query' => array('with')),
    'POST platforms/%' => array('file' => 'platform', 'callback' => 'hosting_api_platform_edit', 'body' => array_merge(array('revision'), $platform), 'write' => 'platform'),
    'GET platforms/%/webhook' => array('file' => 'platform', 'callback' => 'hosting_api_platform_webhook'),
    'POST platforms/%/remove-record' => array('file' => 'platform', 'callback' => 'hosting_api_platform_remove_record', 'body' => array('confirm'), 'write' => 'platform'),
    'GET options/platform' => array('file' => 'platform', 'callback' => 'hosting_api_platform_options'),
    // A whole platform at once.
    'GET platforms/%/upgrade-all' => array('file' => 'whole', 'callback' => 'hosting_api_whole_upgrade_read'),
    'POST platforms/%/upgrade-all' => array('file' => 'whole', 'callback' => 'hosting_api_whole_upgrade_start', 'body' => array('to', 'build_mode', 'build_version', 'build_scope', 'build_level', 'build_security', 'build_name'), 'write' => 'platform'),
    'GET platforms/%/move-sites' => array('file' => 'whole', 'callback' => 'hosting_api_whole_move_read', 'query' => array('to', 'after')),
    'POST platforms/%/move-sites' => array('file' => 'whole', 'callback' => 'hosting_api_whole_move_start', 'body' => array('to', 'sites', 'record', 'next'), 'write' => 'platform'),
    'GET platforms/%/packages' => array('file' => 'package', 'callback' => 'hosting_api_package_platform', 'query' => array('name', 'type', 'after', 'rows', 'state')),
    'GET sites/%/packages' => array('file' => 'package', 'callback' => 'hosting_api_package_site', 'query' => array('name', 'type', 'state', 'after', 'rows')),
    'GET sites/%/options/migrate/%' => array('file' => 'package', 'callback' => 'hosting_api_package_compare'),
    // People: the accounts of the panel. None of them takes a role.
    'GET people' => array('file' => 'people', 'callback' => 'hosting_api_person_list', 'query' => array('name', 'status', 'role', 'after', 'rows')),
    'POST people' => array('file' => 'people', 'callback' => 'hosting_api_person_create', 'body' => array('name', 'mail', 'password', 'active', 'notify'), 'write' => 'account', 'lock' => array('people', 'hosting_api_person_check_may_create')),
    'GET people/%' => array('file' => 'people', 'callback' => 'hosting_api_person_read'),
    'POST people/%' => array('file' => 'people', 'callback' => 'hosting_api_person_edit', 'body' => array('revision', 'name', 'mail', 'password', 'active'), 'write' => 'person'),
    'POST people/tasks' => array('file' => 'people', 'callback' => 'hosting_api_person_several', 'body' => array('type', 'people'), 'write' => 'account', 'lock' => array('people', 'hosting_api_person_check_may_list')),
    'POST people/%/cancel' => array('file' => 'people', 'callback' => 'hosting_api_person_cancel', 'body' => array('way', 'confirm'), 'write' => 'person'),
    'GET options/person' => array('file' => 'people', 'callback' => 'hosting_api_person_options'),
    'POST account/name' => array('file' => 'people', 'callback' => 'hosting_api_person_own_name', 'body' => array('name'), 'write' => 'account'),
    // The own second step. Three of the calls store nothing, so they need no
    // request key and leave no record: a key and codes are in their answers.
    'GET account/second-step' => array('file' => 'second_step', 'callback' => 'hosting_api_second_step_read', 'second step' => TRUE),
    'POST account/second-step/begin' => array('file' => 'second_step', 'callback' => 'hosting_api_second_step_begin', 'body' => array('current'), 'second step' => TRUE),
    'POST account/second-step/check' => array('file' => 'second_step', 'callback' => 'hosting_api_second_step_check', 'body' => array('setup', 'code', 'address'), 'second step' => TRUE),
    'POST account/second-step/codes' => array('file' => 'second_step', 'callback' => 'hosting_api_second_step_codes', 'body' => array('current')),
    'POST account/second-step/finish' => array('file' => 'second_step', 'callback' => 'hosting_api_second_step_finish', 'body' => array('setup'), 'write' => 'account', 'second step' => TRUE),
    'POST account/second-step/off' => array('file' => 'second_step', 'callback' => 'hosting_api_second_step_off', 'body' => array('current'), 'write' => 'account', 'asks password' => TRUE),
  );
}

/**
 * Answers the call and ends the request.
 */
function hosting_api_answer_call() {
  // Nothing of a call goes into a browser session, a message least of all.
  drupal_save_session(FALSE);
  // Some room for the last answer of a call that has used up its memory.
  $GLOBALS['hosting_api_room'] = str_repeat(' ', 1048576);
  register_shutdown_function('hosting_api_answer_broken');
  try {
    hosting_api_answer(200, hosting_api_call());
  }
  catch (HostingApiRefusal $e) {
    $codes = hosting_api_codes();
    $error = array('code' => $e->word, 'message' => $e->getMessage());
    if ($e->fields) {
      // An object even when the only name is a number.
      $error['fields'] = (object) $e->fields;
    }
    if ($e->current) {
      $error['current'] = $e->current;
    }
    hosting_api_answer($codes[$e->word][0], array('ok' => FALSE, 'error' => $error));
  }
  catch (Exception $e) {
    hosting_api_answer_failed($e);
  }
  // An Error of PHP 7 and later; on PHP 5.6 no such class exists and this
  // catches nothing.
  catch (Throwable $e) {
    hosting_api_answer_failed($e);
  }
}

/**
 * Answers a call that PHP itself has ended: out of memory, and before PHP 7 any
 * error in the code.
 *
 * Nothing it wrote stays: the database takes back what was not finished as soon
 * as the first connection goes.
 */
function hosting_api_answer_broken() {
  $error = error_get_last();
  if (!$error || !in_array($error['type'], array(E_ERROR, E_PARSE, E_CORE_ERROR, E_COMPILE_ERROR, E_RECOVERABLE_ERROR)) || headers_sent() || !empty($GLOBALS['hosting_api_sent'])) {
    return;
  }
  unset($GLOBALS['hosting_api_room']);
  // The reason is not to go with the change it ended.
  Database::closeConnection();
  $reason = substr((string) strtok($error['message'], "\n"), 0, 500);
  hosting_api_send(500, hosting_api_failed(new ErrorException($reason, 0, $error['type'], $error['file'], $error['line'])));
}

/**
 * Answers "failed" with a number that finds the reason.
 */
function hosting_api_answer_failed($e) {
  hosting_api_answer(500, hosting_api_failed($e));
}

/**
 * Keeps the reason of a failure and returns the answer with its number.
 *
 * The reason is kept in a table of this module: BOA switches Drupal's logs off
 * on its panels, and their PHP can write into no log of the server. The words
 * of a database error can hold what was sent, so only its numbers are kept.
 */
function hosting_api_failed($e) {
  $reference = substr(bin2hex(drupal_random_bytes(8)), 0, 12);
  $facts = array(
    '%reference' => $reference,
    '%class' => get_class($e),
    '%message' => $e instanceof PDOException ? 'database error ' . implode(' ', array_slice((array) $e->errorInfo, 0, 2)) : $e->getMessage(),
    '%line' => $e->getLine(),
    '%file' => $e->getFile(),
  );
  for ($try = 0; $try < 2; $try++) {
    try {
      db_insert('hosting_api_failure')->fields(array(
        'reference' => $reference,
        'uid' => $GLOBALS['user']->uid,
        'address' => substr($_SERVER['REQUEST_METHOD'] . ' ' . $_GET['q'], 0, 128),
        'reason' => strtr('%class: %message (line %line of %file)', $facts),
        'created' => REQUEST_TIME,
      ))->execute();
      break;
    }
    catch (Exception $ignored) {
      // The connection may be what failed: once more on a new one. A database
      // that takes no writes keeps no reason either.
      Database::closeConnection();
    }
  }
  try {
    watchdog('hosting_api', 'A call of the panel interface failed, reference %reference: %class: %message (line %line of %file).', $facts, WATCHDOG_ERROR);
  }
  catch (Exception $ignored) {
    // As above.
  }
  return array(
    'ok' => FALSE,
    'error' => array(
      'code' => 'failed',
      'message' => 'Something went wrong. Give this reference to the operator of the server: ' . $reference . '.',
      'reference' => $reference,
    ),
  );
}

/**
 * Sends an answer and ends the request.
 */
function hosting_api_answer($http, $answer) {
  hosting_api_send($http, $answer);
  drupal_exit();
}

/**
 * Sends an answer.
 */
function hosting_api_send($http, $answer) {
  // Whatever a module or a PHP notice printed on the way is no part of it.
  if (ob_get_level() && ob_get_length()) {
    ob_clean();
  }
  $names = array(
    200 => 'OK', 400 => 'Bad Request', 401 => 'Unauthorized', 403 => 'Forbidden',
    404 => 'Not Found', 409 => 'Conflict', 422 => 'Unprocessable Entity',
    429 => 'Too Many Requests', 500 => 'Internal Server Error', 503 => 'Service Unavailable',
  );
  $text = drupal_json_encode($answer);
  if (!is_string($text)) {
    // A text that is no UTF-8 got through: the caller still gets an answer.
    $http = 500;
    $text = '{"ok":false,"error":{"code":"failed","message":"The answer could not be written."}}';
  }
  drupal_add_http_header('Status', $http . ' ' . $names[$http]);
  drupal_add_http_header('Content-Type', 'application/json; charset=utf-8');
  drupal_add_http_header('X-Content-Type-Options', 'nosniff');
  hosting_api_no_cache();
  print $text;
  $GLOBALS['hosting_api_sent'] = TRUE;
}

/**
 * Does what the call asks for and returns the answer.
 */
function hosting_api_call() {
  // The caller first, before anything about the request is looked at.
  $token = hosting_api_check_caller();

  // A browser that is signed in to the panel is not the caller this is for:
  // the two ways to sign in never mix. Read from the header as it was sent:
  // Drupal puts a session name of its own into $_COOKIE on HTTPS.
  if (isset($_SERVER['HTTP_COOKIE']) && preg_match('/(^|[;,\s])S?SESS[^=;]*=/i', $_SERVER['HTTP_COOKIE'])) {
    hosting_api_refuse('bad_request', 'The interface takes no cookie of the panel.');
  }

  list($route, $args, $address) = hosting_api_find_route($_SERVER['REQUEST_METHOD'], $_GET['q']);

  // Whoever has not signed in is told so before the panel's state.
  $request = array('address' => $address, 'args' => $args, 'token' => $token, 'sign_in' => NULL);
  if (empty($route['open'])) {
    $request['sign_in'] = hosting_api_resume_sign_in($token, !empty($route['second step']));
  }
  if (empty($route['always'])) {
    hosting_api_check_open_for_person(empty($route['open']) && empty($route['in maintenance']));
  }

  $request['query'] = hosting_api_read_query(isset($route['query']) ? $route['query'] : array());
  $request['body'] = hosting_api_read_body(isset($route['body']) ? $route['body'] : array());

  module_load_include('inc', 'hosting_api', 'hosting_api.' . $route['file']);
  if (!empty($route['write'])) {
    module_load_include('inc', 'hosting_api', 'hosting_api.write');
    return hosting_api_write($route, $request);
  }
  return array('ok' => TRUE, 'data' => $route['callback']($request));
}

/**
 * Refuses the call.
 */
function hosting_api_refuse($word, $message = '', $fields = array(), $current = array()) {
  throw new HostingApiRefusal($word, $message, $fields, $current);
}

/**
 * Lets in only the program that holds this server's key for this panel.
 *
 * @return string
 *   The person's token as sent, or ''.
 */
function hosting_api_check_caller() {
  $key = hosting_api_box_key();
  if ($key === '') {
    hosting_api_refuse('api_off');
  }
  $sent = isset($_SERVER['HTTP_AUTHORIZATION']) ? $_SERVER['HTTP_AUTHORIZATION'] : '';
  $parts = array();
  $formed = is_string($sent) && preg_match('/^Aegir ([0-9a-f]{64})(?:\.([0-9a-f]{64}))?$/D', $sent, $parts);
  if (!$formed || !hash_equals($key, $parts[1])) {
    hosting_api_refuse('not_allowed', 'This program may not use the panel interface.');
  }
  return isset($parts[2]) ? $parts[2] : '';
}

/**
 * The route of a call, the node numbers in its path, and its address.
 */
function hosting_api_find_route($method, $path) {
  if ($method !== 'GET' && $method !== 'POST') {
    hosting_api_refuse('bad_request', 'The interface answers to GET and POST.');
  }
  $parts = explode('/', (string) $path);
  if (array_shift($parts) !== 'aegir-api' || array_shift($parts) !== 'v1') {
    hosting_api_refuse('not_found');
  }
  $args = array();
  foreach ($parts as $i => $part) {
    if ($part === '%') {
      // The routes' own word for a number is no number.
      hosting_api_refuse('not_found');
    }
    if (preg_match('/^[1-9][0-9]{0,9}$/D', $part)) {
      $args[] = (int) $part;
      $parts[$i] = '%';
    }
  }
  $address = implode('/', $parts);
  $routes = hosting_api_routes();
  if (isset($routes[$method . ' ' . $address])) {
    return array($routes[$method . ' ' . $address], $args, $address);
  }
  $other = ($method === 'GET') ? 'POST' : 'GET';
  if (isset($routes[$other . ' ' . $address])) {
    hosting_api_refuse('bad_request', 'This address answers to ' . $other . '.');
  }
  hosting_api_refuse('not_found');
}

/**
 * The fields behind the question mark; an unknown one is refused by name.
 */
function hosting_api_read_query($known) {
  $query = $_GET;
  unset($query['q']);
  hosting_api_check_names($query, $known);
  foreach ($query as $name => $value) {
    if (!is_string($value)) {
      hosting_api_refuse('bad_request', 'The field ' . $name . ' takes one value.');
    }
  }
  // The panel's site form reads "platform" there by itself.
  $_GET = array('q' => $_GET['q']);
  return $query;
}

/**
 * The JSON object a POST carries; an unknown field is refused by name.
 */
function hosting_api_read_body($known) {
  if ($_SERVER['REQUEST_METHOD'] !== 'POST') {
    return array();
  }
  $type = isset($_SERVER['CONTENT_TYPE']) ? $_SERVER['CONTENT_TYPE'] : '';
  if (!preg_match('#^application/json\s*(;\s*charset="?utf-8"?\s*)?$#iD', $type)) {
    hosting_api_refuse('bad_request', 'The body has to be JSON, with the content type application/json.');
  }
  // One byte more than the limit shows a body that is too long, whatever
  // length it announced.
  $raw = (string) file_get_contents('php://input', FALSE, NULL, 0, HOSTING_API_BODY_LIMIT + 1);
  if (strlen($raw) > HOSTING_API_BODY_LIMIT) {
    hosting_api_refuse('bad_request', 'The body is longer than ' . (HOSTING_API_BODY_LIMIT / 1024) . ' KB.');
  }
  // Its first sign tells {} from []. Never decoded to an object: PHP 5.6 dies
  // of a field name that begins with a null byte.
  $body = json_decode($raw, TRUE, 16);
  if (!is_array($body) || substr(ltrim($raw), 0, 1) !== '{') {
    hosting_api_refuse('bad_request', 'The body has to be one JSON object.');
  }
  hosting_api_check_names($body, $known);
  return $body;
}

/**
 * Refuses a request that holds a field nobody asked for.
 */
function hosting_api_check_names($sent, $known) {
  $fields = array();
  foreach (array_keys($sent) as $name) {
    if (!in_array((string) $name, $known, TRUE)) {
      // The caller's own text comes back in JSON, cut short and in UTF-8.
      $name = drupal_validate_utf8((string) $name) ? drupal_substr((string) $name, 0, 64) : '?';
      $fields[$name] = 'This field is not known here.';
    }
  }
  if ($fields) {
    hosting_api_refuse('unknown_field', '', $fields);
  }
}

/**
 * The code a change would be refused with now, or '' when it may go on.
 */
function hosting_api_write_refusal() {
  $why = hosting_panel_write_refusal();
  $words = array('moving' => 'panel_moving', 'maintenance' => 'maintenance', 'standby' => 'standby');
  return $why === '' ? '' : $words[$why];
}

/**
 * Refuses a call while the panel's own pages are closed to this person.
 *
 * The same people pass as on the pages: nobody while the panel moves, those
 * with the permission while it is in maintenance. A server whose database
 * takes no writes still shows its pages, so reading goes on there.
 *
 * @param bool $maintenance
 *   Whether to ask about maintenance as well. A sign-in does so once it knows
 *   who the person is.
 */
function hosting_api_check_open_for_person($maintenance) {
  if (hosting_panel_is_moving()) {
    hosting_api_refuse('panel_moving');
  }
  if ($maintenance && variable_get('maintenance_mode', 0) && !user_access('access site in maintenance mode')) {
    hosting_api_refuse('maintenance');
  }
}

/**
 * The account a token belongs to, as whom the rest of the call runs.
 *
 * @param bool $set_up
 *   Whether the call is one for who has to set up a second step first.
 *
 * @return object
 *   The row of the sign-in.
 */
function hosting_api_resume_sign_in($token, $set_up = FALSE) {
  if ($token === '') {
    hosting_api_refuse('signed_out');
  }
  $row = db_query('SELECT * FROM {hosting_api_token} WHERE token_hash = :hash', array(
    ':hash' => hash_hmac('sha256', $token, hosting_api_box_key()),
  ))->fetchObject();
  if (!$row) {
    hosting_api_refuse('signed_out');
  }
  $account = FALSE;
  if ($row->created > REQUEST_TIME - HOSTING_API_TOTAL) {
    $account = hosting_api_act_as($row->uid);
  }
  // Another password, set in the panel or by Drush, is another stored hash.
  if (!$account || !hash_equals($row->fingerprint, hosting_api_fingerprint($account))) {
    hosting_api_forget($row);
    hosting_api_refuse('signed_out');
  }
  if (!user_access('use the panel interface')) {
    hosting_api_refuse('not_allowed', 'This account may not use the panel interface.');
  }
  // Whoever has to have a second step and has none gets as far here as in the
  // panel: to setting it up, and out. Asked at each call, also of a sign-in from
  // before the server wanted it.
  if (!$set_up && hosting_api_lacks_second_step($account)) {
    hosting_api_refuse('second_step_first');
  }
  return $row;
}

/**
 * The lock a sign-in, a try of a code and the storing of a second step share.
 */
function hosting_api_second_step_lock($uid) {
  return 'hosting_api:second_step:' . $uid;
}

/**
 * Whether an account has to have a second step of its sign-in and has none.
 */
function hosting_api_lacks_second_step($account) {
  return function_exists('tfa_basic_tfa_required') && variable_get('tfa_enabled', 0)
    && tfa_basic_tfa_required($account) && !tfa_basic_enrolled($account);
}

/**
 * Makes the rest of this request run as one panel account.
 *
 * The only place that does so. The account is read afresh, and what was kept
 * about anybody's access earlier in the request is dropped, so that node
 * access, the panel's own checks and the name a task is queued under all see
 * this person.
 *
 * @return object|false
 *   The account, or FALSE when it is gone or blocked: nothing has changed then.
 */
function hosting_api_act_as($uid) {
  $account = $uid ? user_load($uid, TRUE) : FALSE;
  if (!$account || empty($account->status)) {
    return FALSE;
  }
  drupal_save_session(FALSE);
  $GLOBALS['user'] = $account;
  foreach (array('user_access', 'user_role_permissions', 'node_access', 'node_access_grants', 'node_access_view_all_nodes', 'hosting_client_node_grants', 'menu_get_item') as $kept) {
    drupal_static_reset($kept);
  }
  return $account;
}

/**
 * What a sign-in remembers of the account's password.
 *
 * Made of the stored hash with this server's key, so the row shows nothing
 * about the password and no other server can compare it.
 */
function hosting_api_fingerprint($account) {
  return hash_hmac('sha256', $account->uid . ':' . $account->pass, hosting_api_box_key());
}

/**
 * Forgets one sign-in, as it was read: a new password of the same moment has
 * given its row to a new token.
 */
function hosting_api_forget($row) {
  try {
    db_delete('hosting_api_token')->condition('tid', $row->tid)->condition('token_hash', $row->token_hash)->execute();
  }
  catch (PDOException $e) {
    // A database that takes no writes. The row opens nothing: whoever found it
    // ended refuses the call all the same.
  }
}
